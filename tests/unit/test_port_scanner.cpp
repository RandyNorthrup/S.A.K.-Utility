// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_port_scanner.cpp
/// @brief Unit tests for PortScanner static helpers and presets

#include "sak/port_scanner.h"

#include <QHostAddress>
#include <QSignalSpy>
#include <QTcpServer>
#include <QtTest/QtTest>

#include <thread>

using namespace sak;

class TestPortScanner : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // -- Construction ----------------------------------------------
    void construction_default();
    void construction_nonCopyable();

    // -- getServiceName --------------------------------------------
    void serviceName_http();
    void serviceName_https();
    void serviceName_ssh();
    void serviceName_ftp();
    void serviceName_dns();
    void serviceName_smb();
    void serviceName_rdp();
    void serviceName_unknownPort();

    // -- getPresets ------------------------------------------------
    void presets_nonEmpty();
    void presets_haveValidPorts();
    void presets_haveNames();

    // -- ScanConfig defaults --------------------------------------
    void scanConfig_defaults();
    void openPortResponseIsTheConnectTime();
    void cancelEndsAProbeInFlight();
};

// ===================================================================
// Construction
// ===================================================================

// A loopback port that accepts and never speaks: the banner wait ran its two seconds twice, and
// that wait was reported as the port's response time, above the timeout on the same screen.
void TestPortScanner::openPortResponseIsTheConnectTime() {
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    sak::PortScanner scanner;
    QSignalSpy scanned(&scanner, &sak::PortScanner::portScanned);
    sak::PortScanner::ScanConfig config;
    config.target = QStringLiteral("127.0.0.1");
    config.ports = {server.serverPort()};
    config.timeoutMs = 3000;
    config.grabBanners = true;
    scanner.scan(config);
    QCOMPARE(scanned.size(), 1);
    const auto result = scanned.first().first().value<sak::PortScanResult>();
    QCOMPARE(result.state, sak::PortScanResult::State::Open);
    QVERIFY2(result.responseTimeMs < 1000.0, qPrintable(QString::number(result.responseTimeMs)));
}

void TestPortScanner::construction_default() {
    PortScanner scanner;
    QVERIFY(scanner.parent() == nullptr);
    QVERIFY(!std::is_copy_constructible_v<PortScanner>);
}

void TestPortScanner::construction_nonCopyable() {
    QVERIFY(!std::is_copy_constructible_v<PortScanner>);
    QVERIFY(!std::is_move_constructible_v<PortScanner>);
}

// ===================================================================
// getServiceName
// ===================================================================

void TestPortScanner::serviceName_http() {
    const auto name = PortScanner::getServiceName(80);
    QCOMPARE(name, QStringLiteral("HTTP"));
}

void TestPortScanner::serviceName_https() {
    const auto name = PortScanner::getServiceName(443);
    QCOMPARE(name, QStringLiteral("HTTPS"));
}

void TestPortScanner::serviceName_ssh() {
    const auto name = PortScanner::getServiceName(22);
    QCOMPARE(name, QStringLiteral("SSH"));
}

void TestPortScanner::serviceName_ftp() {
    const auto name = PortScanner::getServiceName(21);
    QCOMPARE(name, QStringLiteral("FTP Control"));
}

void TestPortScanner::serviceName_dns() {
    const auto name = PortScanner::getServiceName(53);
    QCOMPARE(name, QStringLiteral("DNS"));
}

void TestPortScanner::serviceName_smb() {
    const auto name = PortScanner::getServiceName(445);
    QCOMPARE(name, QStringLiteral("SMB"));
}

void TestPortScanner::serviceName_rdp() {
    const auto name = PortScanner::getServiceName(3389);
    QCOMPARE(name, QStringLiteral("RDP"));
}

void TestPortScanner::serviceName_unknownPort() {
    const auto name = PortScanner::getServiceName(59'999);
    // A port absent from the service database returns an empty name (no "Unknown" fallback).
    QVERIFY(name.isEmpty());
}

// ===================================================================
// getPresets
// ===================================================================

void TestPortScanner::presets_nonEmpty() {
    const auto presets = PortScanner::getPresets();
    QVERIFY(!presets.isEmpty());
    QCOMPARE(presets.size(), static_cast<qsizetype>(7));  // kPortPresets has exactly 7 entries
}

void TestPortScanner::presets_haveValidPorts() {
    const auto presets = PortScanner::getPresets();
    for (const auto& preset : presets) {
        QVERIFY(!preset.ports.isEmpty());
        for (const auto port : preset.ports) {
            QVERIFY(port > 0);
        }
    }
}

void TestPortScanner::presets_haveNames() {
    const auto presets = PortScanner::getPresets();
    for (const auto& preset : presets) {
        QVERIFY(!preset.name.isEmpty());
    }
}

// ===================================================================
// ScanConfig defaults
// ===================================================================

void TestPortScanner::scanConfig_defaults() {
    PortScanner::ScanConfig config;
    QVERIFY(config.target.isEmpty());
    QVERIFY(config.ports.isEmpty());
    QCOMPARE(config.portRangeStart, static_cast<uint16_t>(0));
    QCOMPARE(config.portRangeEnd, static_cast<uint16_t>(0));
    QCOMPARE(config.timeoutMs, netdiag::kDefaultPortScanTimeoutMs);
    QCOMPARE(config.maxConcurrent, netdiag::kDefaultMaxConcurrent);
    QCOMPARE(config.grabBanners, true);
}

// Each probe ran on a stack thread its caller joined without bound, and a probe paid no
// attention to Cancel: a port that accepts and never speaks held the scan for its whole banner
// wait (twice two seconds). A probe now ends within one poll of the scanner's cancel.
void TestPortScanner::cancelEndsAProbeInFlight() {
    constexpr int kInFlightMs = 300;
    constexpr int kScanEndMs = 60'000;
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    sak::PortScanner scanner;
    QSignalSpy complete(&scanner, &sak::PortScanner::scanComplete);
    sak::PortScanner::ScanConfig config;
    config.target = QStringLiteral("127.0.0.1");
    config.ports = {server.serverPort()};
    config.timeoutMs = 3000;
    config.grabBanners = true;
    std::thread scan([&scanner, &config]() { scanner.scan(config); });
    QTest::qWait(kInFlightMs);
    scanner.cancel();
    scan.join();
    QTRY_COMPARE_WITH_TIMEOUT(complete.count(), 1, kScanEndMs);
    const auto results = complete.first().at(0).value<QVector<sak::PortScanResult>>();
    QCOMPARE(results.size(), 1);
    // A probe that waited out its banner timers reports the port Open; one Cancel ended reports
    // that it was cancelled.
    QCOMPARE(results.first().errorMessage, QStringLiteral("Port scan cancelled"));
}

QTEST_MAIN(TestPortScanner)
#include "test_port_scanner.moc"
