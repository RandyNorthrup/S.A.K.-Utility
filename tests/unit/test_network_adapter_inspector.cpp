// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_network_adapter_inspector.cpp
/// @brief Unit tests for NetworkAdapterInspector static helpers

#include "sak/network_adapter_inspector.h"
#include "sak/process_runner.h"

#include <QSignalSpy>
#include <QtTest/QtTest>

#include <algorithm>
#include <limits>
#include <optional>

using namespace sak;

class TestNetworkAdapterInspector : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // -- Construction ----------------------------------------------
    void construction_default();
    void construction_nonCopyable();

    // -- formatLinkSpeed -------------------------------------------
    void formatLinkSpeed_zero();
    void aDisconnectedAdaptersSpeedIsNotKnown();
    void formatLinkSpeed_bitsPerSecond();
    void formatLinkSpeed_kilobits();
    void formatLinkSpeed_megabits();
    void formatLinkSpeed_gigabit();
    void formatLinkSpeed_tenGigabit();
    void formatLinkSpeed_hundredMegabit();

    // -- formatMacAddress ------------------------------------------
    void formatMacAddress_standard();
    void formatMacAddress_allZeros();
    void formatMacAddress_allOnes();
    void formatMacAddress_zeroLength();

    // L5 (v0.9.3): a disabled adapter left the list, so the panel could not enable it again.
    void disabledAdaptersAreReadFromTheAdapterList();
    void aDisabledAdapterAlreadyListedIsNotListedTwice();
    void aScanListsADisabledAdapterSoItCanBeEnabled();
};

// ===================================================================
// Construction
// ===================================================================

void TestNetworkAdapterInspector::construction_default() {
    NetworkAdapterInspector inspector;
    // A default-constructed inspector must not spuriously self-name (the ctor is
    // ": QObject(parent) {}" -- no setObjectName), so objectName() is empty. The prior
    // assertion here was "!isNull() || isNull()", a tautology that could never fail.
    QVERIFY(inspector.objectName().isEmpty());
    QVERIFY(inspector.parent() == nullptr);
}

void TestNetworkAdapterInspector::construction_nonCopyable() {
    QVERIFY(!std::is_copy_constructible_v<NetworkAdapterInspector>);
    QVERIFY(!std::is_copy_assignable_v<NetworkAdapterInspector>);
}

// ===================================================================
// formatLinkSpeed
// ===================================================================

// testpc1: three disconnected Wi-Fi adapters read "1844674407370..." in the Speed column, the
// largest 64-bit value Windows reports for a speed it does not know.
void TestNetworkAdapterInspector::aDisconnectedAdaptersSpeedIsNotKnown() {
    QCOMPARE(sak::NetworkAdapterInspector::knownLinkSpeed(std::numeric_limits<uint64_t>::max()),
             uint64_t{0});
    QCOMPARE(sak::NetworkAdapterInspector::knownLinkSpeed(1'000'000'000ULL),
             uint64_t{1'000'000'000});
    QCOMPARE(
        sak::NetworkAdapterInspector::formatLinkSpeed(
            sak::NetworkAdapterInspector::knownLinkSpeed(std::numeric_limits<uint64_t>::max())),
        QStringLiteral("N/A"));
}

void TestNetworkAdapterInspector::formatLinkSpeed_zero() {
    const auto result = NetworkAdapterInspector::formatLinkSpeed(0);
    QVERIFY(!result.isEmpty());
    QCOMPARE(result, QStringLiteral("N/A"));
}

void TestNetworkAdapterInspector::formatLinkSpeed_bitsPerSecond() {
    const auto result = NetworkAdapterInspector::formatLinkSpeed(500);
    QVERIFY(!result.isEmpty());
    // 500 bps -> 0.5 Kbps, rendered at 'f' precision 0 (rounds to 1).
    QCOMPARE(result, QStringLiteral("1 Kbps"));
}

void TestNetworkAdapterInspector::formatLinkSpeed_kilobits() {
    const auto result = NetworkAdapterInspector::formatLinkSpeed(56'000);
    QVERIFY(!result.isEmpty());
    QCOMPARE(result, QStringLiteral("56 Kbps"));
}

void TestNetworkAdapterInspector::formatLinkSpeed_megabits() {
    const auto result = NetworkAdapterInspector::formatLinkSpeed(10'000'000);
    QVERIFY(!result.isEmpty());
    QCOMPARE(result, QStringLiteral("10 Mbps"));
}

void TestNetworkAdapterInspector::formatLinkSpeed_hundredMegabit() {
    const auto result = NetworkAdapterInspector::formatLinkSpeed(100'000'000);
    QVERIFY(!result.isEmpty());
    QCOMPARE(result, QStringLiteral("100 Mbps"));
}

void TestNetworkAdapterInspector::formatLinkSpeed_gigabit() {
    const auto result = NetworkAdapterInspector::formatLinkSpeed(1'000'000'000);
    QVERIFY(!result.isEmpty());
    QCOMPARE(result, QStringLiteral("1 Gbps"));
}

void TestNetworkAdapterInspector::formatLinkSpeed_tenGigabit() {
    const auto result = NetworkAdapterInspector::formatLinkSpeed(10'000'000'000ULL);
    QVERIFY(!result.isEmpty());
    QCOMPARE(result, QStringLiteral("10 Gbps"));
}

// ===================================================================
// formatMacAddress
// ===================================================================

void TestNetworkAdapterInspector::formatMacAddress_standard() {
    const unsigned char mac[] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    const auto result = NetworkAdapterInspector::formatMacAddress(mac, 6);
    QVERIFY(!result.isEmpty());
    // Uppercase %02X hex, colon-separated (C-locale, platform-independent).
    QCOMPARE(result, QStringLiteral("AA:BB:CC:DD:EE:FF"));
}

void TestNetworkAdapterInspector::formatMacAddress_allZeros() {
    const unsigned char mac[] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    const auto result = NetworkAdapterInspector::formatMacAddress(mac, 6);
    QVERIFY(!result.isEmpty());
    QVERIFY(result.contains("00"));
}

void TestNetworkAdapterInspector::formatMacAddress_allOnes() {
    const unsigned char mac[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    const auto result = NetworkAdapterInspector::formatMacAddress(mac, 6);
    QVERIFY(!result.isEmpty());
    QVERIFY(result.contains("FF", Qt::CaseInsensitive));
}

void TestNetworkAdapterInspector::formatMacAddress_zeroLength() {
    const unsigned char mac[] = {0x00};
    const auto result = NetworkAdapterInspector::formatMacAddress(mac, 0);
    QVERIFY(result.isEmpty());
}

namespace {

// What kDisabledAdaptersScript prints for one disabled Ethernet adapter (Get-NetAdapter, ifType 6).
constexpr auto kOneDisabledAdapterJson =
    R"([{"name":"Test Disabled Adapter","description":"Microsoft Hyper-V Network Adapter #2",)"
    R"("ifIndex":17,"mac":"00-15-5D-01-02-03","ifType":6}])";

}  // namespace

void TestNetworkAdapterInspector::disabledAdaptersAreReadFromTheAdapterList() {
    const auto adapters = sak::NetworkAdapterInspector::parseDisabledAdaptersJson(
        QByteArray(kOneDisabledAdapterJson));
    QCOMPARE(adapters.size(), 1);
    const sak::NetworkAdapterInfo& adapter = adapters.first();
    QCOMPARE(adapter.name, QStringLiteral("Test Disabled Adapter"));
    QCOMPARE(adapter.adapterType, QStringLiteral("Ethernet"));
    QCOMPARE(adapter.macAddress, QStringLiteral("00:15:5D:01:02:03"));
    QCOMPARE(adapter.interfaceIndex, 17U);
    QVERIFY(adapter.admin_disabled);
    QVERIFY(!adapter.isConnected);
    QCOMPARE(adapter.mediaState, QStringLiteral("Disabled"));
    // PowerShell prints one adapter as a bare object; garbage lists none.
    QCOMPARE(sak::NetworkAdapterInspector::parseDisabledAdaptersJson(
                 R"({"name":"Wi-Fi","ifType":71})")
                 .first()
                 .adapterType,
             QStringLiteral("WiFi"));
    QVERIFY(sak::NetworkAdapterInspector::parseDisabledAdaptersJson("not json").isEmpty());
}

void TestNetworkAdapterInspector::aDisabledAdapterAlreadyListedIsNotListedTwice() {
    sak::NetworkAdapterInfo active;
    active.name = QStringLiteral("Test Disabled Adapter");
    active.isConnected = false;
    const auto merged = sak::NetworkAdapterInspector::withDisabledAdapters(
        {active},
        sak::NetworkAdapterInspector::parseDisabledAdaptersJson(
            QByteArray(kOneDisabledAdapterJson)));
    QCOMPARE(merged.size(), 1);
    QVERIFY(!merged.first().admin_disabled);
}

// A scan lists the disabled adapter Windows' address list leaves out, marked so the panel offers
// Enable. The adapter list is faked; the enabled adapters are this PC's own.
void TestNetworkAdapterInspector::aScanListsADisabledAdapterSoItCanBeEnabled() {
    const sak::ScopedProcessFaultInjector adapter_list(
        [](const QString& program, const QStringList& args) -> std::optional<sak::ProcessResult> {
            if (!program.endsWith(QStringLiteral("powershell.exe"), Qt::CaseInsensitive) ||
                !args.join(QLatin1Char(' ')).contains(QStringLiteral("Get-NetAdapter"))) {
                return std::nullopt;
            }
            sak::ProcessResult listed;
            listed.exit_code = 0;
            listed.std_out = QString::fromLatin1(kOneDisabledAdapterJson);
            return listed;
        });
    sak::NetworkAdapterInspector inspector;
    QSignalSpy complete(&inspector, &sak::NetworkAdapterInspector::scanComplete);
    inspector.scan();
    QCOMPARE(complete.count(), 1);
    const auto adapters = complete.first().at(0).value<QVector<sak::NetworkAdapterInfo>>();
    const auto disabled = std::find_if(adapters.cbegin(), adapters.cend(), [](const auto& a) {
        return a.name == QStringLiteral("Test Disabled Adapter") && a.admin_disabled;
    });
    QVERIFY2(disabled != adapters.cend(), "the disabled adapter is not in the scan");
    QCOMPARE(disabled->mediaState, QStringLiteral("Disabled"));
}

QTEST_MAIN(TestNetworkAdapterInspector)
#include "test_network_adapter_inspector.moc"
