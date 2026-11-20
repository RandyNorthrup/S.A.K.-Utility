// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_app_action_family_ported_5.cpp
/// @brief sak_app_action, headless (part 5 of 5): restore points, the DNS flush and query, the
/// network reads and diagnostics, and a run's staged artifacts published into its chat.
///
/// Ported from the AI panel's tool-dispatch suite with every assertion kept: each case now
/// drives AiAppActionToolHandler over the service and registry the panel builds
/// (AppActionFamilyFixture), with no AiAssistantPanel. The panel's in-call gate stays with
/// the panel; the fixture's stand-in answers it as the panel's suite did.

#include "sak/ai/ai_prompt_assembler.h"
#include "sak/app_action_registry.h"

#include "../support/ai_app_action_family_fixture.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace sak {

using sak_test::AppActionFamilyFixture;

class TestAiAppActionFamilyPorted5 : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // Keeps the actions' own folders (AppData, Documents) out of the real user's, as the
    // panel's suite did.
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    // ------------------------------------------------------------------
    // W2f: partition.apply_operation. The APPLY execution is never unit-tested (needs
    // a real disk + admin diskpart), so the pure guard resolvePartitionApplyTarget is
    // certified directly with synthetic inventories, plus descriptor flags + gating +
    // arg guards.
    // ------------------------------------------------------------------

    // W-restore-point: diagnostics.create_restore_point is listed mutating + requires_admin (needs
    // elevation), NOT destructive (it ADDS a recovery checkpoint, removes nothing), NOT
    // catastrophic, NOT read_only -- the gate fires at the Assisted-confirm tier.
    void createRestorePointListedMutatingAdmin() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("diagnostics.create_restore_point")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(action.value(QStringLiteral("requires_admin")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("catastrophic")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
            }
        }
        QVERIFY(found);
    }

    // W-restore-point: an empty/absent description is refused up front. This is the op-level guard
    // that keeps an empty string from reaching RestorePointManager::createRestorePoint, whose
    // Q_ASSERT(!description.isEmpty()) would abort a Debug build -- so the op MUST fail cleanly
    // BEFORE the engine. Env-independent (validated before any elevation/PowerShell).
    void createRestorePointEmptyDescriptionFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("diagnostics.create_restore_point")},
            {QStringLiteral("arguments"), QStringLiteral("{\"description\":\"   \"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("description")));
    }

    // W-restore-point: a description longer than the engine's 64-char cap is refused up front, so
    // the op never reports a full label the engine would silently truncate. Env-independent.
    void createRestorePointTooLongDescriptionFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString long_desc(80, QLatin1Char('x'));  // > 64
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("diagnostics.create_restore_point")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"description\":\"%1\"}").arg(long_desc)},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("description")));
    }

    // W-flush-dns: network.flush_dns is listed mutating, NOT requires_admin (flushdns needs no
    // elevation), NOT destructive (the cache repopulates), NOT catastrophic, NOT read_only -- the
    // gate fires at the Assisted-confirm tier.
    void flushDnsListedMutating() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("network.flush_dns")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(!action.value(QStringLiteral("requires_admin")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("catastrophic")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
            }
        }
        QVERIFY(found);
    }

    // W-flush-dns: unlike the other mutating ops (which change adapters / write files / create a
    // real restore point), flushing the DNS cache is harmless + fast, so this actually EXECUTES it
    // in Unattended and asserts an honest success -- covering the real success path end to end
    // (ipconfig /flushdns is always present on Windows and needs no elevation).
    void flushDnsExecutesInUnattended() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.flush_dns")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("Flushed"), Qt::CaseInsensitive));
    }

    // Wave 1 (network): list_adapters drives NetworkAdapterInspector (GetAdaptersAddresses:
    // local, no admin/network) and returns at least the loopback adapter -- deterministic
    // on any Windows host. Read-only, runs ungated.
    void listAdaptersReturnsAdapters() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.list_adapters")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(data.value(QStringLiteral("adapter_count")).toInt() >= 1);
        QVERIFY(!data.value(QStringLiteral("adapters")).toArray().isEmpty());
    }

    // Wave 1 (network): dns_query with no hostname fails cleanly (never queries).
    void dnsQueryMissingHostnameFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.dns_query")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("hostname")));
    }

    // Wave 1 (network): dns_query resolves "localhost" (served by the Windows resolver
    // from the hosts file / built-in, so no external network) -- the op succeeds and the
    // lookup itself succeeds. Runs ungated in a chat/research session.
    void dnsQueryResolvesLocalhost() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.dns_query")},
            {QStringLiteral("arguments"), QStringLiteral("{\"hostname\":\"localhost\"}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(data.value(QStringLiteral("success")).toBool());
    }

    // Wave 1 (network): list_connections enumerates the active TCP/UDP tables. The op always
    // completes (a machine may have any number of sockets, including zero after filtering), so
    // this asserts the structural invariant count == tcp_count + udp_count rather than a fixed
    // number. Local table read, no admin, no network -- deterministic completion.
    void listConnectionsSucceeds() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.list_connections")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(data.contains(QStringLiteral("connections")));
        const int count = data.value(QStringLiteral("count")).toInt();
        const int tcp = data.value(QStringLiteral("tcp_count")).toInt();
        const int udp = data.value(QStringLiteral("udp_count")).toInt();
        QCOMPARE(count, tcp + udp);
    }

    // Wave 1 (network): with both TCP and UDP suppressed the enumeration returns nothing --
    // a deterministic zero-connection success (proves the show_tcp/show_udp config threads
    // through startMonitoring to the engine's refreshNow).
    void listConnectionsTcpUdpOffReturnsEmpty() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.list_connections")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"show_tcp\":false,\"show_udp\":false}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("count")).toInt(), 0);
        QVERIFY(data.value(QStringLiteral("connections")).toArray().isEmpty());
    }

    // Wave 1 (network): list_connections runs UNGATED in a Chat & Research session (read-only,
    // local enumeration mutating nothing), like list_adapters/dns_query.
    void listConnectionsRunsUngatedInChatSession() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.list_connections")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
    }

    // Wave 1 (network): audit_firewall enumerates Windows Firewall rules via INetFwPolicy2 COM
    // (the engine self-initialises COM, so it works on any thread) and runs conflict + gap
    // analysis. Every Windows host ships default rules, so this asserts >=1 rule AND the
    // no-filter invariant matched_rules == total_rules (every rule passes an empty filter).
    void auditFirewallSucceeds() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.audit_firewall")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(data.value(QStringLiteral("total_rules")).toInt() >= 1);
        QCOMPARE(data.value(QStringLiteral("matched_rules")).toInt(),
                 data.value(QStringLiteral("total_rules")).toInt());
        QVERIFY(data.contains(QStringLiteral("conflicts")));
        QVERIFY(data.contains(QStringLiteral("gaps")));
    }

    // Wave 1 (network): a name_filter that matches nothing returns zero rules WITHOUT hiding
    // the fact that the host has rules (total_rules stays >=1) -- proves the filter trims only
    // the returned array, while conflict/gap analysis still runs over the full policy.
    void auditFirewallNameFilterTrimsRulesOnly() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.audit_firewall")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"name_filter\":\"zzz_no_such_rule_zzz_9137\"}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("matched_rules")).toInt(), 0);
        QVERIFY(data.value(QStringLiteral("rules")).toArray().isEmpty());
        QVERIFY(data.value(QStringLiteral("total_rules")).toInt() >= 1);
    }

    // Wave 1 (network): audit_firewall runs UNGATED in a Chat & Research session (read-only COM
    // enumeration, mutates nothing), like the sibling network read ops.
    void auditFirewallRunsUngatedInChatSession() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.audit_firewall")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
    }

    // Wave 1 (network): wifi_scan. The result is HARDWARE-dependent (a host with no WiFi radio,
    // like a CI runner or a desktop, has no networks and may report the adapter unavailable), so
    // this certifies the dispatch + result SHAPE + honest failure classification rather than a
    // fixed network count. Either a success with a well-formed networks array, or an honest
    // failure whose message names the WiFi adapter -- never a malformed result or a crash.
    void wifiScanReturnsWellFormedResult() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.wifi_scan")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.contains(QStringLiteral("success")));
        if (result.value(QStringLiteral("success")).toBool()) {
            const QJsonObject data = result.value(QStringLiteral("data")).toObject();
            QVERIFY(data.contains(QStringLiteral("networks")));
            // The surfaced array is reported EXACTLY and never exceeds the scanned total
            // (network_count is the whole scan; the array is capped). The retired
            // `network_count >= 0` held for every int, including the 0 that toInt() returns
            // for a missing field, so it could not detect a dropped count either.
            const int reported = data.value(QStringLiteral("reported_count")).toInt(-1);
            QCOMPARE(data.value(QStringLiteral("networks")).toArray().size(), reported);
            QVERIFY(data.value(QStringLiteral("network_count")).toInt(-1) >= reported);
            QVERIFY(data.contains(QStringLiteral("channels")));
        } else {
            QVERIFY(result.value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("Wi-Fi"), Qt::CaseInsensitive));
        }
    }

    // Wave 1 (network): wifi_scan is read-only, so it runs UNGATED in a Chat & Research session
    // -- it must never be POLICY-blocked (no failure_class), regardless of whether the scan
    // itself succeeds or reports the adapter unavailable (an operational failure, not a gate).
    void wifiScanRunsUngatedInChatSession() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.wifi_scan")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.contains(QStringLiteral("success")));         // answered, not silently empty
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
    }

    // Network: list_wifi_profiles enumerates the machine's SAVED WiFi profiles (distinct from
    // wifi_scan, which scans nearby APs). ENVIRONMENT-dependent: a host with no WLAN service (CI
    // runner, wired desktop) cannot enumerate and reports an HONEST failure (fail-closed) rather
    // than a misleading "0 profiles" success. Certifies dispatch + SHAPE + honesty + the security
    // invariant that NO key material is surfaced: each listed profile carries only name and
    // security_type, never xml_data / keyMaterial / a "key" field.
    void listWifiProfilesReturnsWellFormedAndKeyless() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.list_wifi_profiles")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.contains(QStringLiteral("success")));
        if (result.value(QStringLiteral("success")).toBool()) {
            const QJsonObject data = result.value(QStringLiteral("data")).toObject();
            QVERIFY(data.contains(QStringLiteral("profiles")));
            // The surfaced array is reported EXACTLY and never exceeds the enumerated total.
            // The retired `profile_count >= 0` held for every int, including the 0 that
            // toInt() returns when profile_count is missing altogether.
            const QJsonArray profiles = data.value(QStringLiteral("profiles")).toArray();
            QCOMPARE(profiles.size(), data.value(QStringLiteral("reported_count")).toInt(-1));
            QVERIFY(data.value(QStringLiteral("profile_count")).toInt(-1) >= profiles.size());
            for (const auto& entry : profiles) {
                const QJsonObject profile = entry.toObject();
                QVERIFY(profile.contains(QStringLiteral("profile_name")));
                QVERIFY(profile.contains(QStringLiteral("security_type")));
                // Security invariant: no re-importable key material ever reaches the model.
                QVERIFY(!profile.contains(QStringLiteral("xml_data")));
                QVERIFY(!profile.contains(QStringLiteral("keyMaterial")));
                QVERIFY(!profile.contains(QStringLiteral("key")));
            }
        } else {
            QVERIFY(result.value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("Wi-Fi"), Qt::CaseInsensitive));
        }
    }

    // Network: list_wifi_profiles is read-only, so it runs UNGATED in a Chat & Research session --
    // never POLICY-blocked, whether or not the enumeration itself succeeds.
    void listWifiProfilesRunsUngatedInChatSession() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.list_wifi_profiles")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.contains(QStringLiteral("success")));         // answered, not silently empty
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
    }

    // Diagnostics: list_restore_points drives RestorePointManager (Get-ComputerRestorePoint via a
    // no-shell bounded process). The outcome is ENVIRONMENT/elevation-dependent: a non-elevated
    // process (like the test runner) may not be able to read the restore-point store, in which
    // case the op reports an HONEST failure (fail-closed) rather than a misleading "0 restore
    // points" success. So this certifies the dispatch + SHAPE + honesty: either a success with
    // the state fields (system_restore_enabled/elevated/count/restore_points), or a failure whose
    // message names restore points -- never a malformed result, and never a confident empty from
    // a failed query.
    void listRestorePointsReturnsWellFormed() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("diagnostics.list_restore_points")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.contains(QStringLiteral("success")));
        if (result.value(QStringLiteral("success")).toBool()) {
            const QJsonObject data = result.value(QStringLiteral("data")).toObject();
            QVERIFY(data.contains(QStringLiteral("system_restore_enabled")));
            QVERIFY(data.contains(QStringLiteral("elevated")));
            QVERIFY(data.contains(QStringLiteral("restore_points")));
            // The surfaced array is reported EXACTLY and never exceeds the queried total.
            // The retired `count >= 0` held for every int, including the 0 that toInt()
            // returns for a missing count -- so a dropped count read as an honest zero.
            const QJsonArray points = data.value(QStringLiteral("restore_points")).toArray();
            QCOMPARE(points.size(), data.value(QStringLiteral("reported_count")).toInt(-1));
            QVERIFY(data.value(QStringLiteral("count")).toInt(-1) >= points.size());
        } else {
            QVERIFY(result.value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("restore points"), Qt::CaseInsensitive));
        }
    }

    // Diagnostics: list_restore_points is read-only, so it runs UNGATED in a Chat & Research
    // session -- never POLICY-blocked (no failure_class), whether or not the query itself
    // succeeds (an unreadable store is an operational failure, not a gate).
    void listRestorePointsRunsUngatedInChatSession() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("diagnostics.list_restore_points")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.contains(QStringLiteral("success")));         // answered, not silently empty
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
    }

    // Diagnostics: read_temperatures drives ThermalMonitor::pollOnce (a bounded no-shell
    // powershell sensor poll). The outcome is ENVIRONMENT/elevation-dependent (a VM / desktop /
    // non-elevated process may expose no readable sensors; some sensors need admin), so this
    // certifies the dispatch + SHAPE + honesty: either a success with the sensors array + counts
    // (possibly zero, phrased as "no readable sensors"), or an honest failure whose message names
    // the sensor query -- never a malformed result. sensor_count == reported when under the cap.
    void readTemperaturesReturnsWellFormed() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("diagnostics.read_temperatures")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.contains(QStringLiteral("success")));
        if (result.value(QStringLiteral("success")).toBool()) {
            const QJsonObject data = result.value(QStringLiteral("data")).toObject();
            QVERIFY(data.contains(QStringLiteral("sensors")));
            // The header comment already claims "sensor_count == reported when under the cap";
            // assert it. The retired `sensor_count >= 0` held for every int, including the 0
            // that toInt() returns for a missing field, so it never checked anything.
            const QJsonArray sensors = data.value(QStringLiteral("sensors")).toArray();
            QCOMPARE(sensors.size(), data.value(QStringLiteral("reported_count")).toInt(-1));
            QVERIFY(data.value(QStringLiteral("sensor_count")).toInt(-1) >= sensors.size());
        } else {
            QVERIFY(result.value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("thermal"), Qt::CaseInsensitive));
        }
    }

    // Diagnostics: read_temperatures is read-only -> UNGATED in a Chat & Research session
    // (never policy-blocked), whether or not sensors are readable.
    void readTemperaturesRunsUngatedInChatSession() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("diagnostics.read_temperatures")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.contains(QStringLiteral("success")));         // answered, not silently empty
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
    }

    // System: list_users drives WindowsUserScanner (NetUserEnum). Env-tolerant: on an elevated
    // host it succeeds with a well-formed user array (>=1: the current account has a profile); on
    // a NON-elevated host the detailed USER_INFO_3 enumeration can be access-denied -> the op must
    // fail HONESTLY (never a fake "0 users" success). Either way the shape is asserted, so the
    // fail-open honesty hole stays closed and the test never flakes on the runner's elevation.
    void listUsersReturnsWellFormed() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("system.list_users")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.contains(QStringLiteral("success")));
        if (result.value(QStringLiteral("success")).toBool()) {
            const QJsonObject data = result.value(QStringLiteral("data")).toObject();
            QVERIFY(data.contains(QStringLiteral("users")));
            const int reported = data.value(QStringLiteral("reported_count")).toInt(-1);
            QCOMPARE(data.value(QStringLiteral("users")).toArray().size(), reported);
            // count is the ENUMERATED total; the surfaced array is capped, never larger. The
            // retired `count >= 0` held for every int, including the 0 that toInt() returns
            // for a missing count -- exactly the fail-open shape this test exists to close.
            QVERIFY(data.value(QStringLiteral("count")).toInt(-1) >= reported);
        } else {
            QVERIFY(result.value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("user account"), Qt::CaseInsensitive));
        }
    }

    // System: list_users is read-only -> UNGATED in a Chat & Research session (never
    // policy-blocked), whether or not the enumeration succeeds.
    void listUsersRunsUngatedInChatSession() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("system.list_users")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.contains(QStringLiteral("success")));         // answered, not silently empty
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
    }

    // Network: list_shares enumerates the LOCAL machine's shares read-only (no write probe).
    // Env-tolerant: NetShareEnum on the local machine succeeds with a well-formed share array
    // (shape asserted, NO fixed count -- a non-admin host may see fewer shares); on failure the op
    // must fail HONESTLY (never a fake "0 shares" success). access_tested is always false (no
    // probe). On success the message states "the local machine".
    void listSharesLocalReturnsWellFormed() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.list_shares")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.contains(QStringLiteral("success")));
        if (result.value(QStringLiteral("success")).toBool()) {
            const QJsonObject data = result.value(QStringLiteral("data")).toObject();
            QVERIFY(data.contains(QStringLiteral("shares")));
            QCOMPARE(data.value(QStringLiteral("access_tested")).toBool(), false);
            const int reported = data.value(QStringLiteral("reported_count")).toInt(-1);
            QCOMPARE(data.value(QStringLiteral("shares")).toArray().size(), reported);
            // count is the ENUMERATED total; the surfaced array is capped, never larger. The
            // retired `count >= 0` held for every int, including the 0 that toInt() returns
            // for a missing count -- the very "fake 0 shares" shape this test guards against.
            QVERIFY(data.value(QStringLiteral("count")).toInt(-1) >= reported);
        } else {
            QVERIFY(result.value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("share"), Qt::CaseInsensitive));
        }
    }

    // Network: list_shares is LOCAL-ONLY by design (no target argument). A prompt-injected model
    // that supplies a hostname must NOT be able to redirect enumeration at a remote host -- the
    // arg is structurally ignored (never reaches NetShareEnum). Proven by: an injected public
    // hostname yields the SAME local behavior (success-with-shape OR honest failure), and the
    // message always refers to "the local machine"/"share", never the injected host.
    void listSharesIgnoresInjectedHostname() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.list_shares")},
            {QStringLiteral("arguments"), QStringLiteral("{\"hostname\":\"8.8.8.8\"}")},
        });
        QVERIFY(result.contains(QStringLiteral("success")));
        const QString message = result.value(QStringLiteral("message")).toString();
        QVERIFY(
            !message.contains(QStringLiteral("8.8.8.8")));  // never enumerated the injected host
        if (result.value(QStringLiteral("success")).toBool()) {
            QVERIFY(message.contains(QStringLiteral("local machine"), Qt::CaseInsensitive));
        } else {
            QVERIFY(message.contains(QStringLiteral("share"), Qt::CaseInsensitive));
        }
    }

    // Network: list_shares is read-only -> UNGATED in a Chat & Research session (never
    // policy-blocked), whether or not enumeration succeeds.
    void listSharesRunsUngatedInChatSession() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.list_shares")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(result.contains(QStringLiteral("success")));         // answered, not silently empty
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
    }

    // Wave 1 (network probes): ping with no target fails cleanly (never sends).
    void pingMissingTargetFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.ping")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("target")));
    }

    // Wave 1 (network probes): ping the loopback (127.0.0.1 -- always reachable, no external
    // network, no admin). The op succeeds AND every echo is received (0% loss). Drives the
    // real NetworkProbeWorker -> ConnectivityTester through AsyncActionInvocation, so this
    // also exercises the worker-thread + timeout + cancel plumbing. Deterministic on Windows.
    void pingLoopbackSucceeds() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.ping")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"target\":\"127.0.0.1\",\"count\":2,\"interval_ms\":0,"
                            "\"timeout_ms\":1000}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("sent")).toInt(), 2);
        QCOMPARE(data.value(QStringLiteral("received")).toInt(), 2);
        QCOMPARE(data.value(QStringLiteral("loss_percent")).toDouble(), 0.0);
    }

    // Wave 1 (network probes): ping runs UNGATED in a Chat & Research session (read-only),
    // exactly like dns_query -- it must never be policy-blocked or gated.
    void pingRunsUngatedInChatSession() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.ping")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"target\":\"127.0.0.1\",\"count\":1,\"interval_ms\":0}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
    }

    // Wave 1 (network probes): traceroute with no target fails cleanly.
    void tracerouteMissingTargetFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.traceroute")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("target")));
    }

    // Wave 1 (network probes): traceroute to the loopback reaches the target in the first
    // hop (ttl=1 echo to 127.0.0.1 replies from 127.0.0.1). Deterministic, no network.
    void tracerouteLoopbackReachesTarget() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.traceroute")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"target\":\"127.0.0.1\",\"max_hops\":5,\"probes_per_hop\":1,"
                            "\"timeout_ms\":1000,\"resolve_hostnames\":false}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(data.value(QStringLiteral("reached_target")).toBool());
    }

    // Wave 1 (network probes): mtr with no target fails cleanly.
    void mtrMissingTargetFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.mtr")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("target")));
    }

    // Wave 1 (network probes): mtr against the loopback runs the requested cycles and reports
    // hop 1 (127.0.0.1) with 0% loss. total_cycles == the requested cycle count because each
    // cycle sends exactly one echo to the first (and only) hop. Deterministic, no network, no
    // admin -- also exercises the continuous-run worker path through AsyncActionInvocation.
    void mtrLoopbackSucceeds() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.mtr")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"target\":\"127.0.0.1\",\"cycles\":2,\"max_hops\":5,"
                            "\"timeout_ms\":1000,\"interval_ms\":0}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("total_cycles")).toInt(), 2);
        // Loopback is exactly one hop: a floor would also pass on a run that invented extra
        // hops, and 0.0% loss on the first hop says nothing about whether the probes were
        // actually sent. sent/received pin the 2 requested cycles reaching that hop.
        QCOMPARE(data.value(QStringLiteral("hop_count")).toInt(), 1);
        const QJsonArray hops = data.value(QStringLiteral("hops")).toArray();
        QCOMPARE(hops.size(), 1);
        const QJsonObject hop = hops.first().toObject();
        QCOMPARE(hop.value(QStringLiteral("hop")).toInt(), 1);
        QCOMPARE(hop.value(QStringLiteral("ip")).toString(), QStringLiteral("127.0.0.1"));
        QCOMPARE(hop.value(QStringLiteral("sent")).toInt(), 2);
        QCOMPARE(hop.value(QStringLiteral("received")).toInt(), 2);
        QCOMPARE(hop.value(QStringLiteral("loss_percent")).toDouble(), 0.0);
    }

    // Wave 1 (network probes): mtr against a resolvable-but-unreachable literal reports an
    // HONEST failure, not a cheerful "0 hops, 0.0% loss" success. 0.0.0.0 resolves locally
    // (numeric literal) but IcmpSendEcho rejects the unspecified destination immediately, so
    // no hop is ever discovered -> empty hop list -> the unreachable guard fires. Deterministic
    // and instant (no timeout wait, no real network). Regression guard for the honesty fix.
    void mtrUnreachableTargetReportsFailure() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.mtr")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"target\":\"0.0.0.0\",\"cycles\":1,\"max_hops\":2,"
                            "\"timeout_ms\":500,\"interval_ms\":0}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("unreachable")));
    }

    // Wave 1 (network probes): mtr runs UNGATED in a Chat & Research session (read-only), like
    // ping/traceroute -- it must never be policy-blocked or gated.
    void mtrRunsUngatedInChatSession() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.mtr")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"target\":\"127.0.0.1\",\"cycles\":1,\"max_hops\":3,"
                            "\"timeout_ms\":1000,\"interval_ms\":0}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
    }

    // Wave 1 (network probes): port_scan with no target fails cleanly.
    void portScanMissingTargetFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.port_scan")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("target")));
    }

    // Wave 1 (network probes): port_scan with a target but NO ports (neither an explicit
    // list nor a valid range) fails before touching the network.
    void portScanRequiresPorts() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.port_scan")},
            {QStringLiteral("arguments"), QStringLiteral("{\"target\":\"127.0.0.1\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("ports")));
    }

    // Wave 1 (network probes): the assistant's port scanner is restricted to local/private
    // targets. A public IP is refused before any connection attempt -- an active scan of an
    // arbitrary third-party host is exactly the prompt-injection abuse vector we bound out.
    void portScanRefusesPublicTarget() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.port_scan")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"target\":\"8.8.8.8\",\"ports\":[443]}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("local")));
    }

    // Wave 1 (network probes): a hostname (which could resolve anywhere) is refused too --
    // the scanner requires a private IP literal or "localhost".
    void portScanRefusesHostnameTarget() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.port_scan")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"target\":\"example.com\",\"ports\":[80]}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        // The private-target screen specifically. A hostname could equally have been refused by
        // a DNS failure or a port-argument error, neither of which is the guard under test --
        // and either would leave a resolvable hostname free to reach a third-party host.
        QCOMPARE(result.value(QStringLiteral("message")).toString(),
                 QStringLiteral("port_scan is limited to local/private targets (loopback, 10/8, "
                                "172.16/12, 192.168/16, link-local, or 'localhost'); scanning "
                                "public or remote hosts is disabled for the assistant -- pass a "
                                "private IP literal"));
    }

    // Wave 1 (network probes): the sequential scan is hard-capped so an unbounded port range
    // cannot become an unbounded wall time. A 1-200 range exceeds the 128-port cap and is
    // refused before any connection attempt.
    void portScanRejectsTooManyPorts() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.port_scan")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"target\":\"127.0.0.1\",\"port_range_start\":1,"
                            "\"port_range_end\":200}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message")).toString().contains(QStringLiteral("128")));
    }

    // Wave 1 (network probes): scanning one closed loopback port succeeds as an OP (the
    // port's state is closed/filtered, but a completed scan is a successful op like a failed
    // DNS lookup) and reports exactly one scanned port. No external network. Small timeout.
    void portScanLoopbackReportsResult() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.port_scan")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"target\":\"127.0.0.1\",\"ports\":[1],\"timeout_ms\":500,"
                            "\"grab_banners\":false}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("scanned_count")).toInt(), 1);
        QCOMPARE(data.value(QStringLiteral("results")).toArray().size(), 1);
    }

    void appActionArtifactsPublishFromPrivateStaging() {
        AppActionFamilyFixture fixture;
        QString error;
        QVERIFY(fixture.store().startSession(QStringLiteral("Action artifacts"), &error));
        AppActionDescriptor descriptor;
        descriptor.id = QStringLiteral("test.atomic_output");
        descriptor.title = QStringLiteral("Atomic output probe");
        descriptor.description = QStringLiteral("Writes one staged artifact");
        descriptor.read_only = true;
        QString staging_root;
        QVERIFY(fixture.registry().registerAction(
            descriptor, [&fixture, &staging_root](const QJsonObject&) {
                staging_root = fixture.service().outputDirectory();
                if (staging_root.isEmpty()) {
                    return AppActionResult{false, QStringLiteral("missing staging"), {}};
                }
                const QString staged = QDir(staging_root).filePath(QStringLiteral("probe.txt"));
                QFile file(staged);
                if (!file.open(QIODevice::WriteOnly) || file.write("probe") != 5 || !file.flush()) {
                    return AppActionResult{false, QStringLiteral("staging write failed"), {}};
                }
                return AppActionResult{
                    true,
                    QStringLiteral("written"),
                    QJsonObject{{QStringLiteral("output_path"), staged}},
                };
            }));

        const QJsonObject result = fixture.runAction(descriptor.id, QJsonObject{});

        QVERIFY(result.value(QStringLiteral("success")).toBool(false));
        const QString published = result.value(QStringLiteral("data"))
                                      .toObject()
                                      .value(QStringLiteral("output_path"))
                                      .toString();
        QVERIFY2(published.contains(QStringLiteral("/artifacts/")), qPrintable(published));
        QVERIFY(!published.startsWith(staging_root));
        QFile file(published);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("probe"));
        QVERIFY(!QFileInfo::exists(staging_root));
    }

    void appActionArtifactImportRejectsStagedJunction() {
        AppActionFamilyFixture fixture;
        QString error;
        QVERIFY(fixture.store().startSession(QStringLiteral("Action redirect"), &error));
        QTemporaryDir outside;
        QVERIFY(outside.isValid());
        QFile outside_file(QDir(outside.path()).filePath(QStringLiteral("outside.txt")));
        QVERIFY(outside_file.open(QIODevice::WriteOnly));
        QCOMPARE(outside_file.write("outside"), static_cast<qint64>(7));
        outside_file.close();

        AppActionDescriptor descriptor;
        descriptor.id = QStringLiteral("test.redirected_output");
        descriptor.title = QStringLiteral("Redirected output probe");
        descriptor.description = QStringLiteral("Plants one staged junction");
        descriptor.read_only = true;
        QVERIFY(
            fixture.registry().registerAction(descriptor, [&fixture, &outside](const QJsonObject&) {
                const QString junction =
                    QDir(fixture.service().outputDirectory()).filePath(QStringLiteral("redirect"));
                const QString command = QDir(qEnvironmentVariable("SystemRoot"))
                                            .filePath(QStringLiteral("System32/cmd.exe"));
                const int exit_code =
                    QProcess::execute(command,
                                      {
                                          QStringLiteral("/d"),
                                          QStringLiteral("/c"),
                                          QStringLiteral("mklink"),
                                          QStringLiteral("/J"),
                                          QDir::toNativeSeparators(junction),
                                          QDir::toNativeSeparators(outside.path()),
                                      });
                return AppActionResult{
                    exit_code == 0,
                    QStringLiteral("junction attempted"),
                    QJsonObject{{QStringLiteral("output_path"), junction}},
                };
            }));

        const QJsonObject result = fixture.runAction(descriptor.id, QJsonObject{});

        QVERIFY(!result.value(QStringLiteral("success")).toBool(true));
        QVERIFY2(result.value(QStringLiteral("message"))
                     .toString()
                     .contains(QStringLiteral("Refusing redirected staged artifact")),
                 qPrintable(result.value(QStringLiteral("message")).toString()));
        QCOMPARE(QFileInfo(outside_file.fileName()).size(), static_cast<qint64>(7));
    }
};

}  // namespace sak

QTEST_MAIN(sak::TestAiAppActionFamilyPorted5)
#include "test_ai_app_action_family_ported_5.moc"
