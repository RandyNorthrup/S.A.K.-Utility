// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_app_action_family_ported_1.cpp
/// @brief sak_app_action, headless (part 1 of 5): the action catalog and its risk flags, Stop
/// reaching an action, the imaging and disk reads, the benchmark descriptor, e-mail profiles,
/// file search, duplicate finding, the organize preview, leftover scans, recoverable-file
/// scans, drive listing and file hashing.
///
/// Ported from the AI panel's tool-dispatch suite with every assertion kept: each case now
/// drives AiAppActionToolHandler over the service and registry the panel builds
/// (AppActionFamilyFixture), with no AiAssistantPanel. The panel's in-call gate stays with
/// the panel; the fixture's stand-in answers it as the panel's suite did.

#include "sak/ai/ai_cancellation_token.h"
#include "sak/ai/ai_prompt_assembler.h"
#include "sak/app_action_registry.h"
#include "sak/app_action_service.h"
#include "sak/app_readonly_actions.h"

#include "../support/ai_app_action_family_fixture.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QScopeGuard>
#include <QSet>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest/QtTest>
#include <QVector>

#include <cstring>

namespace sak {

using sak_test::AppActionFamilyFixture;
using sak_test::runArchiveOp;
using sak_test::writeSampleMbox;
using sak_test::writeTextFile;

class TestAiAppActionFamilyPorted1 : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // Keeps the actions' own folders (AppData, Documents) out of the real user's, as the
    // panel's suite did.
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    // The read-only actions' stand-ins (SAK_CORE_TEST_HOOKS) never outlive their case.
    void cleanup() { clearReadOnlyActionFixturesForTesting(); }

    // sak_app_action "list" returns the seeded built-in action catalog with risk
    // flags, so the assistant can enumerate the app's OWN technician actions headless.
    void appActionListReturnsSeededCatalogWithRiskFlags() {
        AppActionFamilyFixture fixture(createAppQuickActionController());
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("list")},
            {QStringLiteral("action_id"), QString()},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        QCOMPARE(result.value(QStringLiteral("operation")).toString(), QStringLiteral("list"));
        // Exact catalog size: 10 QuickActions + 40 read-only + 26 mutating registrations. A
        // floor would tolerate registrations silently failing (registerAction returns false
        // on a duplicate/empty id) and the assistant losing actions it can no longer reach.
        // 21 -> 24 on 2026-08-27: network.enable_adapter / disable_adapter / rename_adapter
        // (R5-IDX-19c). This assertion is what caught them being added, which is the point.
        // 71 -> 74 on 2026-10-31: the three Microsoft Defender actions that replaced the
        // retired app_run_action manifest path. 74 -> 75 on 2026-11-17:
        // software.undo_leftover_cleanup (v0.9.4 Advanced Uninstall's change journal); 75 -> 76
        // the same day: software.offline_inventory (owner ruling on offline Windows).
        QCOMPARE(result.value(QStringLiteral("action_count")).toInt(), 76);

        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        QSet<QString> admin_maintenance;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            const QString id = action.value(QStringLiteral("id")).toString();
            if (id == QStringLiteral("action.verify_system_files") ||
                id.startsWith(QStringLiteral("action.microsoft_defender_"))) {
                admin_maintenance.insert(id);
                QVERIFY2(action.value(QStringLiteral("requires_admin")).toBool(), qPrintable(id));
                QVERIFY2(action.value(QStringLiteral("mutating")).toBool(), qPrintable(id));
                QVERIFY2(!action.value(QStringLiteral("read_only")).toBool(), qPrintable(id));
            }
        }
        QCOMPARE(admin_maintenance,
                 (QSet<QString>{
                     QStringLiteral("action.verify_system_files"),
                     QStringLiteral("action.microsoft_defender_quick_scan"),
                     QStringLiteral("action.microsoft_defender_full_scan"),
                     QStringLiteral("action.microsoft_defender_signature_update"),
                 }));
    }

    // An unknown app action id is reported cleanly, never dispatched.
    void appActionRunRejectsUnknownId() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("action.does_not_exist")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QCOMPARE(result.value(QStringLiteral("failure_class")).toString(),
                 QStringLiteral("app_action_not_found"));
    }

    // Stop reaches a running app action: the family hands the registry its call's cancel
    // route, so a cancellable action sees the Stop and ends cancelled instead of running on to
    // its own ceiling. (The Stop is requested up front; a family that passed no route would let
    // this action wait its full 10 s and fail with "Stop never reached the action".)
    void appActionRunPassesStopToTheAction() {
        AppActionFamilyFixture fixture;
        AppActionDescriptor descriptor;
        descriptor.id = QStringLiteral("test.waits_for_stop");
        descriptor.title = QStringLiteral("Waits for Stop");
        descriptor.category = QStringLiteral("diagnostics");
        descriptor.read_only = true;
        QVERIFY(fixture.registry().registerCancellableAction(
            descriptor, [](const QJsonObject&, const AppActionCancelCheck& should_cancel) {
                QElapsedTimer waited;
                waited.start();
                while (!(should_cancel && should_cancel())) {
                    if (waited.elapsed() > 10'000) {
                        return AppActionResult{
                            false,
                            QStringLiteral("Stop never reached the action"),
                            {},
                        };
                    }
                    QThread::msleep(5);
                }
                return appActionCancelledResult();
            }));
        fixture.runToken() = ai::CancellationToken::createRoot(QStringLiteral("tool-run"));
        fixture.runToken().cancel(QStringLiteral("user_cancelled"));

        const QJsonObject result = fixture.runAction(QStringLiteral("test.waits_for_stop"),
                                                     QJsonObject{});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QCOMPARE(result.value(QStringLiteral("message")).toString(),
                 QStringLiteral("Action cancelled"));
    }

    // Every app action that drives async work, and every quick action (whose cancel reaches the
    // elevated helper), is registered cancellable -- pinned exactly, so a new async action that
    // forgets its cancel route shows up here.
    void appActionStopReachesEveryAsyncAction() {
        AppActionFamilyFixture fixture(createAppQuickActionController());
        QStringList cancellable;
        for (const AppActionDescriptor& descriptor : fixture.registry().list()) {
            if (fixture.registry().isCancellable(descriptor.id)) {
                cancellable << descriptor.id;
            }
        }
        cancellable.sort();
        QStringList expected{
            QStringLiteral("action.bitlocker_key_backup"),
            QStringLiteral("action.check_disk_errors"),
            QStringLiteral("action.microsoft_defender_full_scan"),
            QStringLiteral("action.microsoft_defender_quick_scan"),
            QStringLiteral("action.microsoft_defender_signature_update"),
            QStringLiteral("action.optimize_power_settings"),
            QStringLiteral("action.reset_network_settings"),
            QStringLiteral("action.screenshot_settings"),
            QStringLiteral("action.system_inventory_report"),
            QStringLiteral("action.verify_system_files"),
            QStringLiteral("diagnostics.run_benchmark"),
            QStringLiteral("imaging.flash_image"),
            QStringLiteral("network.mtr"),
            QStringLiteral("network.ping"),
            QStringLiteral("network.port_scan"),
            QStringLiteral("network.traceroute"),
            QStringLiteral("organizer.find_duplicates"),
            QStringLiteral("organizer.organize_directory"),
            QStringLiteral("organizer.preview_organize"),
            QStringLiteral("partition.apply_operation"),
            QStringLiteral("search.find_in_files"),
            QStringLiteral("software.clean_leftovers"),
            QStringLiteral("software.uninstall_program"),
            QStringLiteral("software.uninstall_uwp_app"),
        };
        expected.sort();
        QCOMPARE(cancellable, expected);
    }

    // A real async action end to end: a Stop requested before the file search starts means the
    // search never starts and reports itself cancelled.
    void appActionStopReachesARealFileSearch() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        AppActionFamilyFixture fixture;
        fixture.runToken() = ai::CancellationToken::createRoot(QStringLiteral("tool-run"));
        fixture.runToken().cancel(QStringLiteral("user_cancelled"));
        const QJsonObject result =
            fixture.runAction(QStringLiteral("search.find_in_files"),
                              QJsonObject{
                                  {QStringLiteral("root_path"), root.path()},
                                  {QStringLiteral("pattern"), QStringLiteral("needle")},
                              });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QCOMPARE(result.value(QStringLiteral("message")).toString(),
                 QStringLiteral("Action cancelled"));
    }

    // W1a: the read-only technician ops are listed alongside the QuickActions with
    // read_only=true and mutating=false, so the per-action human gate is skipped.
    void readOnlyOpsAreListedAsReadOnly() {
        AppActionFamilyFixture fixture(createAppQuickActionController());
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("list")},
            {QStringLiteral("action_id"), QString()},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        // 10 built-in QuickActions + 40 read-only + 26 mutating ops, pinned exactly.
        QCOMPARE(result.value(QStringLiteral("action_count")).toInt(), 76);

        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        QSet<QString> read_only_ids;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("read_only")).toBool()) {
                QVERIFY(!action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                read_only_ids.insert(action.value(QStringLiteral("id")).toString());
            }
        }
        QVERIFY(read_only_ids.contains(QStringLiteral("partition.list_inventory")));
        QVERIFY(read_only_ids.contains(QStringLiteral("partition.preview_operation")));
        QVERIFY(read_only_ids.contains(QStringLiteral("network.list_adapters")));
        QVERIFY(read_only_ids.contains(QStringLiteral("network.dns_query")));
        QVERIFY(read_only_ids.contains(QStringLiteral("network.list_connections")));
        QVERIFY(read_only_ids.contains(QStringLiteral("network.audit_firewall")));
        QVERIFY(read_only_ids.contains(QStringLiteral("network.wifi_scan")));
        QVERIFY(read_only_ids.contains(QStringLiteral("network.list_wifi_profiles")));
        QVERIFY(read_only_ids.contains(QStringLiteral("network.generate_wifi_setup_script")));
        QVERIFY(read_only_ids.contains(QStringLiteral("network.ping")));
        QVERIFY(read_only_ids.contains(QStringLiteral("network.traceroute")));
        QVERIFY(read_only_ids.contains(QStringLiteral("network.mtr")));
        QVERIFY(read_only_ids.contains(QStringLiteral("network.port_scan")));
        QVERIFY(read_only_ids.contains(QStringLiteral("network.list_shares")));
        QVERIFY(read_only_ids.contains(QStringLiteral("security.list_installed_programs")));
        QVERIFY(read_only_ids.contains(QStringLiteral("software.scan_leftovers")));
        QVERIFY(read_only_ids.contains(QStringLiteral("security.scan_vulnerabilities")));
        QVERIFY(read_only_ids.contains(QStringLiteral("imaging.identify_image")));
        QVERIFY(read_only_ids.contains(QStringLiteral("imaging.analyze_iso")));
        QVERIFY(read_only_ids.contains(QStringLiteral("imaging.scan_recoverable")));
        QVERIFY(read_only_ids.contains(QStringLiteral("imaging.list_drives")));
        QVERIFY(read_only_ids.contains(QStringLiteral("search.find_in_files")));
        QVERIFY(read_only_ids.contains(QStringLiteral("organizer.find_duplicates")));
        QVERIFY(read_only_ids.contains(QStringLiteral("organizer.preview_organize")));
        QVERIFY(read_only_ids.contains(QStringLiteral("files.list_archive")));
        QVERIFY(read_only_ids.contains(QStringLiteral("files.scan_directory")));
        QVERIFY(read_only_ids.contains(QStringLiteral("files.hash_file")));
        QVERIFY(read_only_ids.contains(QStringLiteral("backup.preview_app_data")));
        QVERIFY(read_only_ids.contains(QStringLiteral("diagnostics.hardware_scan")));
        QVERIFY(read_only_ids.contains(QStringLiteral("diagnostics.smart_scan")));
        QVERIFY(read_only_ids.contains(QStringLiteral("diagnostics.list_restore_points")));
        QVERIFY(read_only_ids.contains(QStringLiteral("diagnostics.read_temperatures")));
        QVERIFY(read_only_ids.contains(QStringLiteral("system.list_users")));
        QVERIFY(read_only_ids.contains(QStringLiteral("email.read_mbox")));
        QVERIFY(read_only_ids.contains(QStringLiteral("email.search_mbox")));
        QVERIFY(read_only_ids.contains(QStringLiteral("email.read_pst")));
        QVERIFY(read_only_ids.contains(QStringLiteral("email.search_pst")));
        QVERIFY(read_only_ids.contains(QStringLiteral("email.recover_deleted")));
        QVERIFY(read_only_ids.contains(QStringLiteral("diagnostics.run_benchmark")));
        QVERIFY(read_only_ids.contains(QStringLiteral("email.list_profiles")));
    }

    // W1a: identify_image drives the app's FileImageSource detection on a real
    // file -- deterministic, reads no system or network state.
    void identifyImageDetectsGzip() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("sample.img.gz"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            const QByteArray gz = QByteArray::fromHex("1f8b0800000000000003") +
                                  QByteArray(64, '\0');
            QCOMPARE(file.write(gz), static_cast<qint64>(gz.size()));
        }

        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.identify_image")},
            {QStringLiteral("arguments"), QStringLiteral("{\"path\":\"%1\"}").arg(path)},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("format")).toString(), QStringLiteral("gzip"));
        QVERIFY(data.value(QStringLiteral("is_compressed")).toBool());
        QVERIFY(data.value(QStringLiteral("extension_recognized")).toBool());
        QCOMPARE(data.value(QStringLiteral("detection")).toString(), QStringLiteral("extension"));
        QCOMPARE(static_cast<qint64>(data.value(QStringLiteral("size_bytes")).toDouble()),
                 static_cast<qint64>(74));
    }

    // imaging.analyze_iso: build a minimal but REAL ISO 9660 image (system area + a Primary
    // Volume Descriptor at LBA 16 carrying a volume label) and assert the app's IsoAnalyzer reads
    // it back through the op. Deterministic, reads no system/network state.
    void analyzeIsoDetectsMinimalVolume() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("mini.iso"));
        {
            QByteArray iso(18 * 2048, '\0');  // through LBA 17 so PVD + boot-record reads are safe
            const int pvd = 16 * 2048;
            iso.data()[pvd] = 0x01;           // Primary Volume Descriptor type
            std::memcpy(iso.data() + pvd + 1, "CD001", 5);
            iso.data()[pvd + 6] = 0x01;       // version
            const char* label = "SAK_TEST_ISO";
            std::memset(iso.data() + pvd + 40, ' ', 32);  // 32-byte volume-id field, space-padded
            std::memcpy(iso.data() + pvd + 40, label, std::strlen(label));
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(iso), static_cast<qint64>(iso.size()));
        }

        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.analyze_iso")},
            {QStringLiteral("arguments"), QStringLiteral("{\"path\":\"%1\"}").arg(path)},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(data.value(QStringLiteral("is_valid")).toBool());
        QCOMPARE(data.value(QStringLiteral("volume_label")).toString(),
                 QStringLiteral("SAK_TEST_ISO"));
        QCOMPARE(data.value(QStringLiteral("filesystem")).toString(), QStringLiteral("ISO 9660"));
    }

    // imaging.analyze_iso: a readable file that is NOT ISO media is an honest is_valid=false
    // SUCCESS (the read worked; the content simply is not an ISO) -- never a failed-read
    // masquerade.
    void analyzeIsoNonIsoFileReportsInvalid() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("not_an.iso"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(QByteArray(40 * 1024, 'X')), static_cast<qint64>(40 * 1024));
        }
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.analyze_iso")},
            {QStringLiteral("arguments"), QStringLiteral("{\"path\":\"%1\"}").arg(path)},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        QCOMPARE(result.value(QStringLiteral("data"))
                     .toObject()
                     .value(QStringLiteral("is_valid"))
                     .toBool(),
                 false);
    }

    // imaging.analyze_iso: a missing path fails cleanly (IsoAnalyzer's exists() precondition is
    // guaranteed by the op, never violated).
    void analyzeIsoMissingFileFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.analyze_iso")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"path\":\"C:/nonexistent/no_such.iso\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        // The missing-file branch, not the UNC/symlink screens that also refuse this op.
        QCOMPARE(result.value(QStringLiteral("message")).toString(),
                 QStringLiteral("No such image file: C:/nonexistent/no_such.iso"));
    }

    // imaging.analyze_iso: refuse a UNC/network path -- reading it would pull over SMB and could
    // leak credentials (same guard as find_in_files/read_mbox).
    void analyzeIsoRefusesUncPath() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.analyze_iso")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"path\":\"\\\\\\\\server\\\\share\\\\x.iso\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("network"), Qt::CaseInsensitive));
    }

    // diagnostics.run_benchmark: the op-layer routes on 'target'. An unknown target (e.g. the
    // deliberately-unexposed "disk" suite, which would write a test file) is rejected cleanly by
    // the thunk itself -- there is no schema pre-validation, so this certs MY routing/validation
    // branch, not a framework reject. The successful cpu/memory runs are timing-sensitive and
    // covered by the dedicated benchmark-worker unit tests (not re-run here).
    void runBenchmarkRejectsUnknownTarget() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("diagnostics.run_benchmark")},
            {QStringLiteral("arguments"), QStringLiteral("{\"target\":\"disk\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        // "cpu"/"memory" appear in several benchmark messages; only the whole text shows the
        // routing default fell through to the reject rather than running a suite.
        QCOMPARE(result.value(QStringLiteral("message")).toString(),
                 QStringLiteral("benchmark 'target' must be \"cpu\" or \"memory\" (the disk "
                                "benchmark writes a test file and is not exposed as a read-only "
                                "op)"));
    }

    // diagnostics.run_benchmark: the descriptor is registered read-only with a 'target' enum
    // schema (cpu/memory only) and no admin/mutating flags -- so it is allowed in every access
    // mode and never triggers the human gate.
    void runBenchmarkDescriptorIsReadOnly() {
        AppActionFamilyFixture fixture;
        const QJsonObject listing = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("list")},
            {QStringLiteral("action_id"), QString()},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        bool found = false;
        for (const QJsonValue& value : listing.value(QStringLiteral("actions")).toArray()) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() !=
                QStringLiteral("diagnostics.run_benchmark")) {
                continue;
            }
            found = true;
            QVERIFY(action.value(QStringLiteral("read_only")).toBool());
            QVERIFY(!action.value(QStringLiteral("mutating")).toBool());
            QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
            QVERIFY(!action.value(QStringLiteral("requires_admin")).toBool());
            const QJsonObject schema = action.value(QStringLiteral("params")).toObject();
            const QJsonArray enum_vals = schema.value(QStringLiteral("properties"))
                                             .toObject()
                                             .value(QStringLiteral("target"))
                                             .toObject()
                                             .value(QStringLiteral("enum"))
                                             .toArray();
            // The enum is the CLOSED set the model may pass; a size check cannot see "disk"
            // replacing one of them.
            QCOMPARE(enum_vals, QJsonArray({QStringLiteral("cpu"), QStringLiteral("memory")}));
        }
        QVERIFY(found);
    }

    // email.list_profiles: env-dependent enumeration (the real host's mail clients), so assert
    // only shape-level invariants that hold whether or not any client is installed -- an honest
    // success with a bounded profiles array and reported_count <= profile_count. Metadata only:
    // no mailbox contents, no secret export.
    void listEmailProfilesReportsShape() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.list_profiles")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(data.contains(QStringLiteral("profile_count")));
        // The test host reads its (possibly empty) mail config cleanly, so discovery is reliable
        // -- proves the honesty channel reports a complete read, not a masked failure.
        QVERIFY(data.value(QStringLiteral("discovery_complete")).toBool());
        const int profile_count = data.value(QStringLiteral("profile_count")).toInt(-1);
        QVERIFY(profile_count >= 0);
        const QJsonArray profiles = data.value(QStringLiteral("profiles")).toArray();
        QVERIFY(profiles.size() <= profile_count);
        QVERIFY(data.value(QStringLiteral("reported_count")).toInt() == profiles.size());
        for (const QJsonValue& value : profiles) {
            const QJsonObject profile = value.toObject();
            QVERIFY(profile.contains(QStringLiteral("client_type")));
            QVERIFY(profile.contains(QStringLiteral("data_files")));
        }
    }

    // W1a: a read-only op runs even in a chat/research session -- the per-action
    // gate is skipped because it changes nothing (never policy_blocked).
    void readOnlyOpRunsInChatResearchSession() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("blank.img"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(QByteArray(512, '\0')), static_cast<qint64>(512));
        }
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.identify_image")},
            {QStringLiteral("arguments"), QStringLiteral("{\"path\":\"%1\"}").arg(path)},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        QVERIFY(!result.contains(QStringLiteral("failure_class")));
    }

    // W1a: identify_image with no path fails cleanly (never dereferences).
    void identifyImageMissingPathFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.identify_image")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("path")));
    }

    // identify_image now rejects a network/UNC path (it previously had NO UNC guard, so a bare
    // exists()/isFile() on a UNC path would have leaked the NTLM hash).
    void identifyImageRefusesNetworkPath() {
        AppActionFamilyFixture fixture;
        const QString args = QString::fromUtf8(
            QJsonDocument(
                QJsonObject{{QStringLiteral("path"), QStringLiteral("\\\\host\\share\\x.iso")}})
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.identify_image")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("network")));
    }

    // The reparse-point guard (endemic sweep): a model-supplied path that is a symlink/junction is
    // refused BEFORE any following stat, so a link whose target is a UNC share cannot leak the NTLM
    // hash. A Windows .lnk shortcut (creatable unprivileged) is reported by QFileInfo::isSymLink(),
    // so it exercises the same guard as a real NTFS symlink. Covers a read-only op (read_mbox) and
    // a mutating op (compress_zip source) through the shared refuseUnsafePath / pathIsReparsePoint.
    void readMboxRefusesSymlinkPath() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString real = dir.filePath(QStringLiteral("real.mbox"));
        writeSampleMbox(real);
        const QString link = dir.filePath(QStringLiteral("link.mbox.lnk"));
        QVERIFY2(QFile::link(real, link), "Could not create Windows shortcut fixture");
        QVERIFY2(QFileInfo(link).isSymLink(), "Generated .lnk must be reported as a shortcut");
        AppActionFamilyFixture fixture;
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("path"), link}})
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.read_mbox")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("symlink"), Qt::CaseInsensitive));
    }

    void compressZipRefusesSymlinkSource() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString real = dir.filePath(QStringLiteral("real.txt"));
        writeTextFile(real, QByteArrayLiteral("x"));
        const QString link = dir.filePath(QStringLiteral("link.txt.lnk"));
        QVERIFY2(QFile::link(real, link), "Could not create Windows shortcut fixture");
        QVERIFY2(QFileInfo(link).isSymLink(), "Generated .lnk must be reported as a shortcut");
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result =
            runArchiveOp(fixture,
                         QStringLiteral("files.compress_zip"),
                         QJsonObject{
                             {QStringLiteral("sources"), QJsonArray{link}},
                             {QStringLiteral("output_path"), dir.filePath(QStringLiteral("o.zip"))},
                         });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("symlink"), Qt::CaseInsensitive));
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // a guard, not the gate
    }

    // W1b: search.find_in_files drives the real AdvancedSearchController + worker
    // (async, on its own thread) through the AsyncActionInvocation bridge, end to
    // end and deterministically: a temp tree with a known token yields exactly the
    // expected matches, proving completion is delivered onto the worker thread and
    // drained by the local loop.
    void searchFindsMatchesInTempDir() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto write = [&](const QString& name, const QByteArray& content) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(content), static_cast<qint64>(content.size()));
        };
        write(QStringLiteral("a.txt"), "hello NEEDLE world\nsecond line\n");
        write(QStringLiteral("b.txt"), "no match here\nanother NEEDLE token\n");
        write(QStringLiteral("c.txt"), "totally unrelated content\n");

        AppActionFamilyFixture fixture;
        const QString args =
            QStringLiteral("{\"root_path\":\"%1\",\"pattern\":\"NEEDLE\"}").arg(dir.path());
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("search.find_in_files")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("total_matches")).toInt(), 2);
        const QJsonArray matches = data.value(QStringLiteral("matches")).toArray();
        QCOMPARE(matches.size(), 2);
        // The whole reported line, not "it mentions NEEDLE": clampLine() truncating the text
        // or the wrong file's line landing here would both survive a contains() check.
        QSet<QString> lines;
        for (const auto& value : matches) {
            lines.insert(value.toObject().value(QStringLiteral("line_content")).toString());
        }
        QCOMPARE(lines,
                 QSet<QString>({
                     QStringLiteral("hello NEEDLE world"),
                     QStringLiteral("another NEEDLE token"),
                 }));
        // The report-integrity siblings: nothing was dropped, capped, or truncated, and the
        // unmatched third file was still walked.
        QCOMPARE(data.value(QStringLiteral("reported_matches")).toInt(), 2);
        QCOMPARE(data.value(QStringLiteral("report_truncated")).toBool(), false);
        QCOMPARE(data.value(QStringLiteral("search_capped")).toBool(), false);
        // total_files counts files that MATCHED, not files walked: AdvancedSearchWorker emits
        // fileSearched only from the non-empty-matches path, so the unmatched c.txt is absent.
        // Pinned at 2 to record that contract exactly (see R5-G18-4-N1 on the field's name).
        QCOMPARE(data.value(QStringLiteral("total_files")).toInt(), 2);
    }

    // W1b: an ungated read-only search must refuse UNC/network roots, so prompt
    // injection cannot steer it into an SMB/NTLM handshake with an attacker host.
    void searchRejectsNetworkPath() {
        AppActionFamilyFixture fixture;
        // Windows treats ANY two leading separators as a UNC/device root: cover
        // homogeneous (\\, //) and mixed (\/, /\) forms -- all must be refused.
        const QStringList roots = {
            QStringLiteral("\\\\attacker.example.com\\share"),
            QStringLiteral("\\/attacker.example.com\\share"),
            QStringLiteral("/\\attacker.example.com/share"),
            QStringLiteral("//attacker.example.com/share"),
        };
        for (const QString& root : roots) {
            const QString args = QString::fromUtf8(
                QJsonDocument(QJsonObject{
                                  {QStringLiteral("root_path"), root},
                                  {QStringLiteral("pattern"), QStringLiteral("x")},
                              })
                    .toJson(QJsonDocument::Compact));
            const QJsonObject result = fixture.run(QJsonObject{
                {QStringLiteral("operation"), QStringLiteral("run")},
                {QStringLiteral("action_id"), QStringLiteral("search.find_in_files")},
                {QStringLiteral("arguments"), args},
            });
            QVERIFY2(!result.value(QStringLiteral("success")).toBool(), qPrintable(root));
            QVERIFY2(result.value(QStringLiteral("message"))
                         .toString()
                         .contains(QStringLiteral("network")),
                     qPrintable(root));
        }
    }

    // W1b: a search missing a required argument fails cleanly (never starts a worker).
    void searchMissingArgsFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("search.find_in_files")},
            {QStringLiteral("arguments"), QStringLiteral("{\"pattern\":\"x\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("root_path")));
    }

    // organizer.find_duplicates drives the real DuplicateFinderWorker (a QThread) through the
    // AsyncActionInvocation bridge, end to end + deterministically: a temp dir with two byte-
    // identical files plus one unique file yields exactly one duplicate group of two files.
    void findDuplicatesDetectsIdenticalFiles() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto write = [&](const QString& name, const QByteArray& content) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(content), static_cast<qint64>(content.size()));
        };
        write(QStringLiteral("one.bin"), "IDENTICAL DUPLICATE PAYLOAD 12345");
        write(QStringLiteral("copy.bin"), "IDENTICAL DUPLICATE PAYLOAD 12345");
        write(QStringLiteral("unique.bin"), "a totally different payload");

        AppActionFamilyFixture fixture;
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{{QStringLiteral("directories"), QJsonArray{dir.path()}}})
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("organizer.find_duplicates")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("total_groups")).toInt(), 1);
        QCOMPARE(data.value(QStringLiteral("total_duplicate_files")).toInt(), 1);
        const QJsonArray groups = data.value(QStringLiteral("groups")).toArray();
        QCOMPARE(groups.size(), 1);
        QCOMPARE(groups.at(0).toObject().value(QStringLiteral("file_count")).toInt(), 2);
    }

    // organizer.find_duplicates is read-only: it runs (never policy_blocked) even in a
    // chat/research session. An empty temp dir yields an honest zero-duplicate success.
    void findDuplicatesRunsUngatedInChatSession() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{{QStringLiteral("directories"), QJsonArray{dir.path()}}})
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("organizer.find_duplicates")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        QCOMPARE(result.value(QStringLiteral("data"))
                     .toObject()
                     .value(QStringLiteral("total_groups"))
                     .toInt(),
                 0);
    }

    // organizer.find_duplicates refuses UNC/network/device roots (the scan HASHES file contents, so
    // a network root would also pull data over the wire) -- same guard as search.find_in_files.
    void findDuplicatesRejectsNetworkPath() {
        AppActionFamilyFixture fixture;
        const QStringList roots = {
            QStringLiteral("\\\\attacker.example.com\\share"),
            QStringLiteral("//attacker.example.com/share"),
        };
        for (const QString& root : roots) {
            const QString args = QString::fromUtf8(
                QJsonDocument(QJsonObject{{QStringLiteral("directories"), QJsonArray{root}}})
                    .toJson(QJsonDocument::Compact));
            const QJsonObject result = fixture.run(QJsonObject{
                {QStringLiteral("operation"), QStringLiteral("run")},
                {QStringLiteral("action_id"), QStringLiteral("organizer.find_duplicates")},
                {QStringLiteral("arguments"), args},
            });
            QVERIFY2(!result.value(QStringLiteral("success")).toBool(), qPrintable(root));
            QVERIFY2(result.value(QStringLiteral("message"))
                         .toString()
                         .contains(QStringLiteral("network")),
                     qPrintable(root));
        }
    }

    // organizer.find_duplicates with no directories fails cleanly (never starts a worker).
    void findDuplicatesMissingDirsFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("organizer.find_duplicates")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("directories")));
    }

    // organizer.find_duplicates FAILS CLOSED on a nonexistent directory rather than letting the
    // worker silently skip it and return a dishonest "0 duplicates" success (the fail-open honesty
    // rule). Deterministic: a path under a temp dir that was never created cannot exist.
    void findDuplicatesRejectsMissingDirectory() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString missing = dir.filePath(QStringLiteral("no_such_subdir_zzz"));
        AppActionFamilyFixture fixture;
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{{QStringLiteral("directories"), QJsonArray{missing}}})
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("organizer.find_duplicates")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("existing directory")));
    }

    // organizer.preview_organize drives the SAME OrganizerWorker in preview_mode through the
    // AsyncActionInvocation bridge and end to end: three files across two categories yield an
    // accurate per-category plan, and -- the whole point of a dry run -- NOT ONE file is moved and
    // no category subfolder is created.
    void previewOrganizePlansWithoutMoving() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto write = [&](const QString& name) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("x"), static_cast<qint64>(1));
        };
        write(QStringLiteral("a.jpg"));
        write(QStringLiteral("b.png"));
        write(QStringLiteral("c.txt"));

        AppActionFamilyFixture fixture;
        const QJsonObject mapping{
            {QStringLiteral("Images"), QJsonArray{QStringLiteral("jpg"), QStringLiteral("png")}},
            {QStringLiteral("Docs"), QJsonArray{QStringLiteral("txt")}},
        };
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("target_directory"), dir.path()},
                                                {QStringLiteral("category_mapping"), mapping},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("organizer.preview_organize")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("files_to_move")).toInt(), 3);
        QCOMPARE(data.value(QStringLiteral("category_count")).toInt(), 2);
        QCOMPARE(data.value(QStringLiteral("collisions")).toInt(), 0);
        QVERIFY(!data.value(QStringLiteral("plan_truncated")).toBool());  // 3 files, well under cap
        const QJsonObject categories = data.value(QStringLiteral("categories")).toObject();
        QCOMPARE(categories.value(QStringLiteral("Images")).toInt(), 2);
        QCOMPARE(categories.value(QStringLiteral("Docs")).toInt(), 1);

        // A dry run must not touch the filesystem: every source file stays put and no category
        // subfolder was created.
        QVERIFY(QFileInfo(dir.filePath(QStringLiteral("a.jpg"))).isFile());
        QVERIFY(QFileInfo(dir.filePath(QStringLiteral("b.png"))).isFile());
        QVERIFY(QFileInfo(dir.filePath(QStringLiteral("c.txt"))).isFile());
        QVERIFY(!QFileInfo(dir.filePath(QStringLiteral("Images"))).exists());
        QVERIFY(!QFileInfo(dir.filePath(QStringLiteral("Docs"))).exists());
    }

    // organizer.preview_organize is read-only: it runs (never policy_blocked) even in a
    // chat/research session, since it moves nothing.
    void previewOrganizeRunsUngatedInChatSession() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research
        const QJsonObject mapping{{QStringLiteral("Docs"), QJsonArray{QStringLiteral("txt")}}};
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("target_directory"), dir.path()},
                                                {QStringLiteral("category_mapping"), mapping},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("organizer.preview_organize")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        QCOMPARE(result.value(QStringLiteral("data"))
                     .toObject()
                     .value(QStringLiteral("files_to_move"))
                     .toInt(),
                 0);
    }

    // organizer.preview_organize refuses UNC/network/device targets before any stat (a symlink or
    // literal UNC target would leak the NTLM hash on the directory scan) -- same guard as the
    // apply.
    void previewOrganizeRejectsNetworkPath() {
        AppActionFamilyFixture fixture;
        const QJsonObject mapping{{QStringLiteral("Docs"), QJsonArray{QStringLiteral("txt")}}};
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("target_directory"),
                                                 QStringLiteral("\\\\attacker.example.com\\share")},
                                                {QStringLiteral("category_mapping"), mapping},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("organizer.preview_organize")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("network")));
    }

    // software.scan_leftovers with no program_name fails cleanly (never resolves/scans).
    void scanLeftoversMissingNameFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("software.scan_leftovers")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("program_name")));
    }

    // software.scan_leftovers is read-only: even in a chat/research session it RUNS (never
    // policy_blocked) and, for a program that does not exist, returns an honest resolution failure
    // rather than a masked success. Deterministic: a random GUID-like name is never an installed
    // program's exact display name.
    void scanLeftoversUnknownProgramRunsUngatedAndFailsHonestly() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("program_name"),
                               QStringLiteral("NoSuchProgram_5f3c1a9e-dead-beef")},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("software.scan_leftovers")},
            {QStringLiteral("arguments"), args},
        });
        // Ran (not policy_blocked) and honestly reports the program was not found.
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        const QString message = result.value(QStringLiteral("message")).toString();
        QVERIFY2(!message.contains(QStringLiteral("policy")), qPrintable(message));
        QVERIFY2(message.contains(QStringLiteral("No installed program")) ||
                     message.contains(QStringLiteral("installed-programs registry")),
                 qPrintable(message));
    }

    // software.scan_leftovers advanced=true drives an ADVANCED-level scan of a uniquely-named
    // installed program (resolve refuses ambiguous display names) and emits the honesty fields the
    // fail-open fix added. The scan itself is a stand-in (setReadOnlyActionLeftoverScanForTesting):
    // the real LeftoverScanner walked this PC's registry, services, tasks and firewall rules for
    // about a minute and proved only the PC. The stand-in records the level the action asked for
    // (the regression guard if the advanced wiring is reverted), returns one planted item, and then
    // reports a failed scheduled-tasks phase, which must come back as scan_complete=false with the
    // phase named (the mapping a healthy host could never trigger).
    void scanLeftoversAdvancedRunsAtAdvancedLevel() {
        QList<ScanLevel> levels;
        bool tasks_phase_ok = true;
        setReadOnlyActionLeftoverScanForTesting(
            [&levels, &tasks_phase_ok](
                const ProgramInfo& program, ScanLevel level, LeftoverScanReliability* reliability) {
                levels.append(level);
                if (reliability != nullptr) {
                    reliability->scheduled_tasks_ok = tasks_phase_ok;
                }
                LeftoverItem item;
                item.type = LeftoverItem::Type::Folder;
                item.path = QDir(program.installLocation).filePath(QStringLiteral("Planted"));
                item.description = QStringLiteral("planted leftover");
                return QVector<LeftoverItem>{item};
            });
        const auto reset_scan = qScopeGuard([] { setReadOnlyActionLeftoverScanForTesting({}); });
        ProgramInfo planted_program;
        planted_program.displayName = QStringLiteral("SAK Deterministic Fixture");
        planted_program.registryKeyPath = QStringLiteral("HKCU/SAK/DeterministicFixture");
        planted_program.installLocation = QDir::tempPath();
        setReadOnlyActionProgramsForTesting({planted_program}, true);
        AppActionFamilyFixture fixture;
        const QString unique = uniqueListedProgram(fixture);
        QCOMPARE(unique, planted_program.displayName);

        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("program_name"), unique},
                                                {QStringLiteral("advanced"), true},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = runScanLeftovers(fixture, args);
        QVERIFY2(result.value(QStringLiteral("success")).toBool(),
                 qPrintable(result.value(QStringLiteral("message")).toString()));
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("scan_level")).toString(), QStringLiteral("advanced"));
        QCOMPARE(levels.size(), qsizetype{1});
        QVERIFY(levels.front() == ScanLevel::Advanced);
        QCOMPARE(data.value(QStringLiteral("item_count")).toInt(), 1);
        QCOMPARE(data.value(QStringLiteral("failed_system_phases")).toArray().size(), 0);
        QVERIFY(data.value(QStringLiteral("scan_complete")).toBool(false));

        // A phase that failed is reported, never passed off as a complete scan.
        tasks_phase_ok = false;
        const QJsonObject partial = runScanLeftovers(fixture, args);
        const QJsonObject partial_data = partial.value(QStringLiteral("data")).toObject();
        QVERIFY(!partial_data.value(QStringLiteral("scan_complete")).toBool(true));
        QCOMPARE(partial_data.value(QStringLiteral("failed_system_phases")).toArray(),
                 QJsonArray{QStringLiteral("scheduled_tasks")});
        QVERIFY2(partial.value(QStringLiteral("message"))
                     .toString()
                     .contains(QStringLiteral("results are partial")),
                 qPrintable(partial.value(QStringLiteral("message")).toString()));
    }

    // imaging.scan_recoverable with no image_path fails cleanly (never opens/scans).
    void scanRecoverableMissingImageFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.scan_recoverable")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("image_path")));
    }

    // imaging.scan_recoverable drives the real FileRecoveryEngine end to end + deterministically:
    // an image blob with an embedded JPEG (SOI ... EOI) between junk yields exactly one carved
    // candidate. It is read-only (runs in a chat/research session) and returns METADATA ONLY -- no
    // recovered file content leaves the process.
    void scanRecoverableCarvesEmbeddedJpeg() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString img_path = dir.filePath(QStringLiteral("disk.img"));
        {
            QFile file(img_path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QByteArray blob;
            blob.append(QByteArray(64, '\0'));                         // leading junk
            blob.append(QByteArray::fromHex("ffd8ffe000104a464946"));  // JPEG SOI + APP0 "JFIF"
            blob.append(QByteArray(128, 'x'));                         // body
            blob.append(QByteArray::fromHex("ffd9"));                  // JPEG EOI
            blob.append(QByteArray(64, '\0'));                         // trailing junk
            QCOMPARE(file.write(blob), static_cast<qint64>(blob.size()));
        }

        AppActionFamilyFixture fixture;
        // Chat & Research (read-only runs ungated)
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("image_path"), img_path}})
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.scan_recoverable")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(data.value(QStringLiteral("source_read_only")).toBool());
        // The whole small image is read, so coverage is complete (honest scan_complete flag).
        QVERIFY(data.value(QStringLiteral("scan_complete")).toBool());
        // The blob embeds exactly one JPEG (single SOI..EOI), so the carver yields exactly
        // one candidate. `>= 1` / `!isEmpty()` would also pass if junk carved spuriously or
        // the count double-reported; pin the exact one.
        QCOMPARE(data.value(QStringLiteral("candidate_count")).toInt(), 1);
        const QJsonArray candidates = data.value(QStringLiteral("candidates")).toArray();
        QCOMPARE(candidates.size(), 1);
        const QJsonObject first = candidates.at(0).toObject();
        // The whole carve, not just its extension: the offset/size are what a later recover
        // would slice out of the image, so an off-by-one there recovers the WRONG bytes.
        QCOMPARE(first.value(QStringLiteral("format")).toString(), QStringLiteral("JPEG image"));
        QCOMPARE(first.value(QStringLiteral("extension")).toString(), QStringLiteral("jpg"));
        QCOMPARE(first.value(QStringLiteral("offset_bytes")).toInt(), 64);
        QCOMPARE(first.value(QStringLiteral("size_bytes")).toInt(), 140);
        QCOMPARE(first.value(QStringLiteral("id")).toString(),
                 QStringLiteral("recovered_000000000040.jpg"));
        // Metadata only: never a recovered-content field.
        QVERIFY(!first.contains(QStringLiteral("recovered_bytes")));
        QVERIFY(!first.contains(QStringLiteral("content")));
    }

    // imaging.scan_recoverable refuses UNC/network/device image paths before opening (a symlink or
    // literal UNC target would leak the NTLM hash on the read-only open).
    void scanRecoverableRejectsNetworkPath() {
        AppActionFamilyFixture fixture;
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("image_path"),
                               QStringLiteral("\\\\attacker.example.com\\share\\disk.img")},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.scan_recoverable")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("network")));
    }

    // imaging.list_drives drives the app's OWN DriveScanner::enumerateDrivesOnce end to end. Every
    // real host has at least PhysicalDrive0, so a healthy run reports >=1 drive with the flag set a
    // technician needs (removable/read-only) and metadata only -- no drive data. Env-dependent: a
    // locked-down sandbox that cannot open a physical drive even for metadata reports an HONEST
    // failure (never a misleading "0 drives" success), which this test accepts via QSKIP.
    void listDrivesReportsPhysicalDrives() {
        DriveInfo fixed;
        fixed.devicePath = QStringLiteral("\\\\.\\PhysicalDrive40");
        fixed.name = QStringLiteral("Fixed fixture");
        fixed.size = 1024;
        fixed.blockSize = 512;
        fixed.busType = QStringLiteral("SATA");
        DriveInfo removable_drive = fixed;
        removable_drive.devicePath = QStringLiteral("\\\\.\\PhysicalDrive41");
        removable_drive.name = QStringLiteral("Removable fixture");
        removable_drive.isRemovable = true;
        setReadOnlyActionDrivesForTesting({fixed, removable_drive}, true);
        AppActionFamilyFixture fixture;
        // Chat & Research (read-only runs ungated)
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.list_drives")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("drive_count")).toInt(), 2);
        QVERIFY(data.value(QStringLiteral("reported_count")).toInt() >= 1);
        QVERIFY(data.value(QStringLiteral("enumeration_complete")).isBool());
        QCOMPARE(data.value(QStringLiteral("filtered_removable_only")).toBool(), false);
        const int removable = data.value(QStringLiteral("removable_count")).toInt(-1);
        QVERIFY(removable <= data.value(QStringLiteral("drive_count")).toInt());
        const QJsonArray drives = data.value(QStringLiteral("drives")).toArray();
        QVERIFY(!drives.isEmpty());
        QCOMPARE(drives.size(), data.value(QStringLiteral("reported_count")).toInt(-1));
        // removable_count really tallies the removable drives in the set that was returned:
        // this listing is unfiltered and (like the sibling filter cert) well under the 64-drive
        // ceiling, so counting the is_removable flags must reproduce it exactly. The retired
        // `removable >= 0` held for every int -- including the 0 that toInt() hands back when
        // removable_count is missing entirely -- so it asserted nothing.
        int removable_in_list = 0;
        for (const QJsonValue& value : drives) {
            if (value.toObject().value(QStringLiteral("is_removable")).toBool()) {
                ++removable_in_list;
            }
        }
        QCOMPARE(removable_in_list, removable);
        const QJsonObject first = drives.at(0).toObject();
        QCOMPARE(first.value(QStringLiteral("device_path")).toString(), fixed.devicePath);
        QVERIFY(first.contains(QStringLiteral("size_bytes")));
        QVERIFY(first.contains(QStringLiteral("is_removable")));
        QVERIFY(first.contains(QStringLiteral("is_read_only")));
        QVERIFY(first.contains(QStringLiteral("bus_type")));
        QVERIFY(first.value(QStringLiteral("mount_points")).isArray());
        // Metadata only: no drive-content field ever leaves the op.
        QVERIFY(!first.contains(QStringLiteral("data")));
        QVERIFY(!first.contains(QStringLiteral("bytes")));
    }

    // removable_only really filters (non-vacuous): if the filter were a no-op the removable listing
    // would report drive_count entries, so reported_count == removable_count fails whenever a fixed
    // (non-removable) system disk exists -- true on every normal host. Totals stay accurate under
    // the filter, and every listed drive is removable.
    void listDrivesRemovableOnlyReallyFilters() {
        DriveInfo fixed;
        fixed.devicePath = QStringLiteral("\\\\.\\PhysicalDrive40");
        fixed.name = QStringLiteral("Fixed fixture");
        fixed.size = 1024;
        fixed.blockSize = 512;
        DriveInfo removable_drive = fixed;
        removable_drive.devicePath = QStringLiteral("\\\\.\\PhysicalDrive41");
        removable_drive.name = QStringLiteral("Removable fixture");
        removable_drive.isRemovable = true;
        setReadOnlyActionDrivesForTesting({fixed, removable_drive}, true);
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);

        const auto run_list = [&fixture](bool removable_only) {
            const QString args = QString::fromUtf8(
                QJsonDocument(QJsonObject{{QStringLiteral("removable_only"), removable_only}})
                    .toJson(QJsonDocument::Compact));
            return fixture.run(QJsonObject{
                {QStringLiteral("operation"), QStringLiteral("run")},
                {QStringLiteral("action_id"), QStringLiteral("imaging.list_drives")},
                {QStringLiteral("arguments"), args},
            });
        };

        const QJsonObject all = run_list(false);
        QVERIFY(all.value(QStringLiteral("success")).toBool());
        const QJsonObject all_data = all.value(QStringLiteral("data")).toObject();
        const int drive_count = all_data.value(QStringLiteral("drive_count")).toInt();
        const int removable_count = all_data.value(QStringLiteral("removable_count")).toInt();
        QCOMPARE(drive_count, 2);
        QCOMPARE(removable_count, 1);
        // Unfiltered listing reports the full set (drives are always well under the cap).
        QCOMPARE(all_data.value(QStringLiteral("reported_count")).toInt(), drive_count);

        const QJsonObject rem = run_list(true);
        QVERIFY(rem.value(QStringLiteral("success")).toBool());
        const QJsonObject rem_data = rem.value(QStringLiteral("data")).toObject();
        QVERIFY(rem_data.value(QStringLiteral("filtered_removable_only")).toBool());
        // Totals are unchanged by the filter; only the surfaced list narrows to removable drives.
        QCOMPARE(rem_data.value(QStringLiteral("drive_count")).toInt(), drive_count);
        QCOMPARE(rem_data.value(QStringLiteral("removable_count")).toInt(), removable_count);
        QCOMPARE(rem_data.value(QStringLiteral("reported_count")).toInt(), removable_count);
        const QJsonArray rem_drives = rem_data.value(QStringLiteral("drives")).toArray();
        for (const QJsonValue& value : rem_drives) {
            QVERIFY(value.toObject().value(QStringLiteral("is_removable")).toBool());
        }
    }

    // files.hash_file drives the app's OWN file_hasher end to end + deterministically: the file
    // content "abc" has the well-known SHA-256 ba7816bf...15ad. Read-only, returns the hex digest
    // + size only.
    void hashFileComputesKnownSha256() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file_path = dir.filePath(QStringLiteral("data.bin"));
        {
            QFile file(file_path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("abc", 3), static_cast<qint64>(3));
        }

        AppActionFamilyFixture fixture;
        // Chat & Research (read-only runs ungated)
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("path"), file_path}})
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("files.hash_file")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("algorithm")).toString(), QStringLiteral("sha256"));
        QCOMPARE(data.value(QStringLiteral("hash")).toString(),
                 QStringLiteral(
                     "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
        QCOMPARE(data.value(QStringLiteral("size_bytes")).toDouble(), 3.0);
    }

    // The algorithm arg selects MD5; MD5("abc") = 900150983cd24fb0d6963f7d28e17f72.
    void hashFileMd5Selectable() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file_path = dir.filePath(QStringLiteral("data.bin"));
        {
            QFile file(file_path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("abc", 3), static_cast<qint64>(3));
        }

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("path"), file_path},
                              {QStringLiteral("algorithm"), QStringLiteral("md5")},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("files.hash_file")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("algorithm")).toString(), QStringLiteral("md5"));
        QCOMPARE(data.value(QStringLiteral("hash")).toString(),
                 QStringLiteral("900150983cd24fb0d6963f7d28e17f72"));
    }

    // Missing path fails cleanly (never hashes).
    void hashFileMissingPathFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("files.hash_file")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("path")));
    }

    // An unknown algorithm is rejected before any file open.
    void hashFileRejectsBadAlgorithm() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file_path = dir.filePath(QStringLiteral("data.bin"));
        {
            QFile file(file_path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("abc", 3), static_cast<qint64>(3));
        }
        AppActionFamilyFixture fixture;
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("path"), file_path},
                              {QStringLiteral("algorithm"), QStringLiteral("sha1")},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("files.hash_file")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("algorithm")));
    }

    // files.hash_file refuses UNC/network/device paths before opening (a symlink or literal UNC
    // target would leak the NTLM hash on the read-only open) -- the shared refuseUnsafePath guard.
    void hashFileRejectsNetworkPath() {
        AppActionFamilyFixture fixture;
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("path"),
                               QStringLiteral("\\\\attacker.example.com\\share\\secret.bin")},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("files.hash_file")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("network")));
    }

private:
    // The one installed-program name the listing holds exactly once (empty when the listing fails).
    static QString uniqueListedProgram(AppActionFamilyFixture& fixture) {
        const QJsonObject listed = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("security.list_installed_programs")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        const QJsonArray programs = listed.value(QStringLiteral("data"))
                                        .toObject()
                                        .value(QStringLiteral("programs"))
                                        .toArray();
        QMap<QString, int> counts;
        for (const auto& value : programs) {
            const QString name = value.toObject().value(QStringLiteral("name")).toString();
            counts.insert(name, counts.value(name) + 1);
        }
        for (const auto& value : programs) {
            const QString candidate = value.toObject().value(QStringLiteral("name")).toString();
            if (!candidate.isEmpty() && counts.value(candidate) == 1) {
                return candidate;
            }
        }
        return {};
    }

    static QJsonObject runScanLeftovers(AppActionFamilyFixture& fixture, const QString& args) {
        return fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("software.scan_leftovers")},
            {QStringLiteral("arguments"), args},
        });
    }
};

}  // namespace sak

QTEST_MAIN(sak::TestAiAppActionFamilyPorted1)
#include "test_ai_app_action_family_ported_1.moc"
