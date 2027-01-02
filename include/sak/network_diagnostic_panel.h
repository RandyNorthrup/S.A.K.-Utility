// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file network_diagnostic_panel.h
/// @brief Main UI panel for Network Diagnostics & Troubleshooting

#pragma once

// sak::AdapterAdminOutcome -- the outcome type every adapter mutation this panel launches returns.
#include "sak/network_adapter_admin.h"
#include "sak/network_diagnostic_types.h"
#include "sak/network_reset_safeguard.h"
#include "sak/quick_action_controller.h"

#include <QComboBox>
#include <QFuture>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QPair>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTabWidget>
#include <QTextEdit>
#include <QWidget>

#include <expected>
#include <functional>
#include <memory>
#include <type_traits>

class QVBoxLayout;
class QGroupBox;
class QCheckBox;
class QMenu;
class QTreeWidget;
class NetworkDiagnosticPanelTests;  // unit-test friend (global namespace)

namespace sak {

class NetworkDiagnosticController;
class LogToggleSwitch;

namespace ui {
class ViewEmptyState;
}  // namespace ui

/// @brief Network Diagnostics & Troubleshooting Panel
///
/// Sub-tabbed interface with adapter inspector (always visible),
/// diagnostic tool tabs (Ping, Traceroute, MTR, DNS, Port Scan,
/// Bandwidth, WiFi, Connections, Firewall, Shares), and a Generate Report action.
/// @brief What Diagnose opens for an adapter: its Windows troubleshooter, or the Settings page
///        that replaces it where msdt.exe has been removed from Windows. Pure.
struct AdapterDiagnosePlan {
    bool use_settings{false};
    QString settings_page;
    QString diagnostic_id;
};
[[nodiscard]] AdapterDiagnosePlan adapterDiagnosePlan(const QString& adapter_type,
                                                      bool msdt_present);

class NetworkDiagnosticPanel : public QWidget {
    Q_OBJECT
    friend class ::NetworkDiagnosticPanelTests;

public:
    /// @param quick_actions Runs Reset Network; it must outlive the panel
    explicit NetworkDiagnosticPanel(QuickActionController& quick_actions,
                                    QWidget* parent = nullptr);
    ~NetworkDiagnosticPanel() override;

    NetworkDiagnosticPanel(const NetworkDiagnosticPanel&) = delete;
    NetworkDiagnosticPanel& operator=(const NetworkDiagnosticPanel&) = delete;
    NetworkDiagnosticPanel(NetworkDiagnosticPanel&&) = delete;
    NetworkDiagnosticPanel& operator=(NetworkDiagnosticPanel&&) = delete;

    /// @brief Access the log toggle switch for MainWindow connection

    /// @brief Access the adapter-tab log toggle for MainWindow connection

    /// @brief Access the adapter section widget for external tab placement
    [[nodiscard]] QWidget* adapterWidget() const { return m_adapterWidget; }

    /// @brief The diagnostic tools' tabs, whose change clears the status bar (MainWindow)
    [[nodiscard]] QTabWidget* toolTabs() const { return m_toolTabs; }

    /// @brief The audit's conflicts as the Conflicts box shows them: each sentence once, with how
    ///        many pairs of rules it stands for when more than one.
    [[nodiscard]] static QString firewallConflictsText(
        const QVector<sak::FirewallConflict>& conflicts);

Q_SIGNALS:
    void statusMessage(const QString& message, int timeout_ms);
    void progressUpdate(int current, int maximum);
    void logOutput(const QString& message);

private Q_SLOTS:
    // Adapter
    void onRefreshAdapters();
    void onAdaptersScanComplete(QVector<sak::NetworkAdapterInfo> adapters);
    void onAdapterSelectionChanged();
    void onCopyAdapterConfig();
    void onBackupEthernetSettings();
    void onRestoreEthernetSettings();

    // Adapter context menu
    void showAdapterContextMenu(const QPoint& pos);
    void onAdapterStatus();
    void onAdapterProperties();
    void onAdapterEnable();
    void onAdapterDisable();
    void onAdapterDiagnose();
    void onAdapterRename();
    void onSetStaticIp();
    void onSetDnsServers();
    void onEnableDhcp();
    void onReleaseDhcpLease();
    void onRenewDhcpLease();
    void onOpenAdapterSettings();
    void onViewBluetoothDevices();

    // Ping
    void onStartPing();
    void onStopPing();
    void onPingReply(sak::PingReply reply);
    void onPingComplete(sak::PingResult result);

    // Traceroute
    void onStartTraceroute();
    void onStopTraceroute();
    void onTracerouteHop(sak::TracerouteHop hop);
    void onTracerouteComplete(sak::TracerouteResult result);

    // MTR
    void onStartMtr();
    void onStopMtr();
    void onMtrUpdate(QVector<sak::MtrHopStats> hops, int cycle);
    void onMtrComplete(sak::MtrResult result);

    // DNS
    void onDnsQuery();
    void onDnsReverseLookup();
    void onDnsCompare();
    void onDnsFlushCache();
    void onDnsQueryComplete(sak::DnsQueryResult result);
    void onDnsComparisonComplete(sak::DnsServerComparison comparison);

    // Port Scanner
    void onPortPresetChanged(int index);
    void onStartPortScan();
    void onStopPortScan();
    void onPortScanned(sak::PortScanResult result);
    void onPortScanComplete(QVector<sak::PortScanResult> results);
    void onPortScanProgress(int scanned, int total);

    // Bandwidth
    void onStartBandwidthTest();
    void onStopBandwidthTest();
    void onStartIperfServer();
    void onStopIperfServer();
    void onRunHttpSpeedTest();
    void onStopHttpSpeedTest();
    void onBandwidthComplete(sak::BandwidthTestResult result);
    void onHttpSpeedComplete(double down, double up, double latency);

    // WiFi
    void onScanWiFi();
    void onStartContinuousWiFi();
    void onStopContinuousWiFi();
    void onWiFiScanComplete(QVector<sak::WiFiNetworkInfo> networks);

    // Connections
    void onStartConnectionMonitor();
    void onStopConnectionMonitor();
    void onConnectionsUpdated(QVector<sak::ConnectionInfo> connections);

    // Firewall
    void onAuditFirewall();
    void onFirewallAuditComplete(QVector<sak::FirewallRule> rules,
                                 QVector<sak::FirewallConflict> conflicts,
                                 QVector<sak::FirewallGap> gaps);

    // Shares
    void onDiscoverShares();
    void onSharesDiscovered(QVector<sak::NetworkShareInfo> shares);

    // LAN Transfer
    void onStartLanTransferServer();
    void onStopLanTransferServer();
    void onRunLanTransferTest();
    void onLanTransferProgress(double current_mbps, double elapsed_sec, qint64 total_bytes);
    void onLanTransferComplete(sak::LanTransferResult result);

    // Controller
    void onOperationFinished(int finished_state);
    /// Says in the status bar what is running for as long as it runs. The line a tool writes when
    /// it starts is a message that goes after a few seconds, and "Ready" stood there while a ping
    /// went on (screen check, 2027-01-01).
    void showRunningWork();
    void onError(QString error);

    // Button reset helpers for onOperationFinished
    void resetDiagnosticButtons(int finished_state);
    void resetToolButtons(int finished_state);
    void setBandwidthRunButtons(bool enabled);
    [[nodiscard]] QString noBandwidthResultText() const;

    // Report
    void onGenerateReportClicked();

    // Quick Action
    void onResetNetworkClicked();
    void onResetNetworkFinished(const QuickAction::ExecutionResult& result);

private:
    // -- UI Setup --
    void setupUi();
    void setupKeyboardShortcuts();
    QWidget* createAdapterSection();
    void setupAdapterToolbar(QWidget* parent, QVBoxLayout* layout);
    void setupAdapterTable(QWidget* parent, QVBoxLayout* layout);
    void setupAdapterDetailLabel(QWidget* parent, QVBoxLayout* layout);
    QWidget* createPingTab();
    void setupPingConfig(QWidget* widget, QVBoxLayout* layout);
    void setupPingControls(QWidget* widget, QVBoxLayout* layout);
    void setupPingResults(QWidget* widget, QVBoxLayout* layout);
    QWidget* createTracerouteTab();
    void setupTracerouteConfig(QWidget* widget, QVBoxLayout* layout);
    void setupTracerouteControls(QWidget* widget, QVBoxLayout* layout);
    void setupTracerouteResults(QWidget* widget, QVBoxLayout* layout);
    QWidget* createMtrTab();
    void setupMtrConfig(QWidget* widget, QVBoxLayout* layout);
    void setupMtrControls(QWidget* widget, QVBoxLayout* layout);
    void setupMtrResults(QWidget* widget, QVBoxLayout* layout);
    QWidget* createDnsTab();
    void setupDnsConfig(QWidget* widget, QVBoxLayout* layout);
    void setupDnsControls(QWidget* widget, QVBoxLayout* layout);
    void setupDnsResults(QWidget* widget, QVBoxLayout* layout);
    QWidget* createPortScanTab();
    void setupPortScanConfig(QWidget* widget, QVBoxLayout* layout);
    void setupPortScanControls(QWidget* widget, QVBoxLayout* layout);
    void setupPortScanResults(QWidget* widget, QVBoxLayout* layout);
    QWidget* createBandwidthTab();
    void setupBandwidthIperfConfig(QWidget* widget, QVBoxLayout* iperf_layout);
    void setupBandwidthIperfControls(QWidget* widget, QVBoxLayout* iperf_layout);
    void setupBandwidthIperfResults(QWidget* widget, QVBoxLayout* iperf_layout);
    void setupBandwidthHttpSection(QWidget* widget, QVBoxLayout* layout);
    QWidget* createWiFiTab();
    void setupWifiControls(QWidget* widget, QVBoxLayout* layout);
    void setupWifiTable(QWidget* widget, QVBoxLayout* layout);
    void setupWifiStatusLabel(QWidget* widget, QVBoxLayout* layout);
    QWidget* createConnectionsTab();
    void setupConnectionsConfig(QWidget* widget, QVBoxLayout* layout);
    void setupConnectionsControls(QWidget* widget, QVBoxLayout* layout);
    void setupConnectionsTable(QWidget* widget, QVBoxLayout* layout);
    QWidget* createFirewallTab();
    void setupFirewallToolbar(QWidget* widget, QVBoxLayout* layout);
    void setupFirewallRuleTable(QWidget* widget, QVBoxLayout* layout);
    void setupFirewallAnalysis(QWidget* widget, QVBoxLayout* layout);
    QWidget* createSharesTab();
    QWidget* createLanTransferTab();
    QGroupBox* createLanServerGroup(QWidget* parent);
    /// A server's "Listen on" list: the connected adapters' addresses, filled by
    /// refreshListenAddressChoices once the adapters are scanned.
    [[nodiscard]] QComboBox* createListenAddressCombo(QWidget* parent,
                                                      const QString& accessible_name);
    /// Refill both servers' "Listen on" lists from m_adapters. Each starts on the address that
    /// server last used when it is still offered, else on the adapter holding the default route.
    void refreshListenAddressChoices();
    /// Start Server's tooltip and the stopped server's status say when the chosen listen address
    /// needs Run as Admin (BandwidthTester::serverNeedsElevation).
    void updateIperfServerAdminNote();
    void onIperfServerTestServed(const IperfServedTest& test);
    /// The address chosen in @p combo, remembered under @p settings_key for the next run. Null
    /// when nothing is chosen, which the controller refuses with a message.
    [[nodiscard]] QString takeListenAddress(QComboBox* combo, QAnyStringView settings_key);
    QGroupBox* createLanClientGroup(QWidget* parent);
    void connectSignals();
    void connectUiSignals();
    void connectAdapterUiSignals();
    void connectProbeUiSignals();
    void connectBandwidthWifiUiSignals();
    void connectConnectionsContextSignals();
    void connectControllerCoreSignals();
    void connectControllerAdapterPingTraceMtrSignals();
    void connectControllerDnsPortSignals();
    void connectControllerBandwidthSignals();
    void connectControllerWifiConnectionsFirewallSharesSignals();
    void connectReportAndEthernetSignals();
    void connectFirewallFilterSignals();
    void createResetNetworkAction();

    // -- Adapter detail formatting --
    [[nodiscard]] QString formatAdapterIdentity(const sak::NetworkAdapterInfo& adapter) const;
    [[nodiscard]] QString formatAdapterAddressing(const sak::NetworkAdapterInfo& adapter) const;
    [[nodiscard]] QString formatAdapterGatewayDns(const sak::NetworkAdapterInfo& adapter) const;
    [[nodiscard]] QString formatAdapterStatus(const sak::NetworkAdapterInfo& adapter) const;

    // -- Adapter context menu helpers --
    [[nodiscard]] const NetworkAdapterInfo* selectedAdapter() const;
    /// The adapter a backup is restored to: the only one there is, or the user's choice from a list
    /// that starts on @p preferred. Empty if they cancel.
    [[nodiscard]] QString chooseRestoreTarget(const QStringList& adapters,
                                              const QString& preferred);
    /// Restore a backup file. @p clicked_adapter is the adapter a right-click chose; from the
    /// toolbar it is empty, and the list starts on the backed-up adapter's name, then its type.
    void restoreEthernetSettings(const QString& clicked_adapter);
    /// Ask before a reset, naming what it clears, from a read-only capture of every adapter.
    void confirmResetNetwork(const std::expected<sak::NetworkSettingsCapture, QString>& capture);
    /// "Connected", "No valid address" (only a self-assigned 169.254.x.x) or "Disconnected".
    [[nodiscard]] QString adapterStatusText(const NetworkAdapterInfo& adapter) const;
    // Runs ONE adapter operation from sak/network_adapter_admin.h on a worker thread and reports
    // its outcome back on the GUI thread. This panel supplies the thread, the confirmation dialogs
    // and the reporting; it does not build or run the command. Per the owner's R5-IDX-19b ruling
    // the GUI points at the headless seam rather than carrying a second implementation -- the two
    // it used to carry had already drifted apart from the ones the assistant drives.
    void launchAdapterWork(std::function<sak::AdapterAdminOutcome()> work,
                           std::function<void(const sak::AdapterAdminOutcome&)> report);
    void addTypeSpecificMenuItems(QMenu& menu, const NetworkAdapterInfo& adapter);
    void buildIpConfigSubmenu(QMenu& parent, const NetworkAdapterInfo& adapter);
    void populateStatusTree(QTreeWidget* tree, const NetworkAdapterInfo& adapter);
    void populateStatusIpv4(QTreeWidget* tree, const NetworkAdapterInfo& adapter);
    void populateStatusIpv6(QTreeWidget* tree, const NetworkAdapterInfo& adapter);
    void populateStatusStatistics(QTreeWidget* tree, const NetworkAdapterInfo& adapter);
    void addStatusCategory(QTreeWidget* tree,
                           const QString& category,
                           const QVector<QPair<QString, QString>>& items);
    // Runs the modal static-IP entry dialog, prefilled from the adapter's current IPv4
    // configuration. On accept, hands back the trimmed field text and returns true;
    // returns false if the user canceled.
    bool promptStaticIpInput(const NetworkAdapterInfo& adapter, sak::StaticIpv4Setup& setup);
    // Runs the modal rename dialog and VALIDATES the typed name with the same rule the headless
    // network.rename_adapter action uses. Returns true, with @p new_name set, only for a name
    // that is safe to hand to netsh; returns false on cancel, on an unchanged/empty name, and on
    // a rejected name (having already told the user why).
    bool promptForNewAdapterName(const QString& current_name, QString& new_name);
    void applyStaticIp(const QString& adapter_name, const sak::StaticIpv4Setup& setup);
    void applyDnsServers(const QString& adapter_name,
                         const QString& primary,
                         const QString& secondary);

    // -- Result table context menus --
    void showPingContextMenu(const QPoint& pos);
    void showTracerouteContextMenu(const QPoint& pos);
    void showMtrContextMenu(const QPoint& pos);
    void showDnsContextMenu(const QPoint& pos);
    void showPortScanContextMenu(const QPoint& pos);
    void showWiFiContextMenu(const QPoint& pos);
    void showConnectionsContextMenu(const QPoint& pos);
    void showFirewallContextMenu(const QPoint& pos);
    void showSharesContextMenu(const QPoint& pos);
    void copyFirewallPorts();
    void copyFirewallRuleDetails();
    void addCommonTableActions(QMenu& menu, QTableWidget* table, const QString& export_name);
    void copySelectedRows(QTableWidget* table);
    void copyAllRows(QTableWidget* table);
    void exportTableToCsv(QTableWidget* table, const QString& default_name);
    /// The write half of exportTableToCsv: @p table as CSV at @p path, staged in its held folder
    /// and published by name (a link at the folder or the name is never written through).
    void writeTableCsv(QTableWidget* table, const QString& path);
    void copyTableCellValue(QTableWidget* table, int column);

    // -- Controller --
    std::unique_ptr<NetworkDiagnosticController> m_controller;
    // The application's one quick-action controller, shared with the Backup and Restore and
    // Diagnostics panels and the assistant; this panel reacts only to its own reset.
    QuickActionController& m_quick_actions;

    // In-flight launchAdapterWork() futures (several are MUTATING adapter admin ops). Tracked so
    // ~NetworkDiagnosticPanel can bounded-wait any still running instead of letting the mutation
    // run detached past teardown; each carries its own process timeout so the wait is bounded.
    // Finished futures are pruned on each new call so this never grows unbounded.
    QList<QFuture<sak::AdapterAdminOutcome>> m_pending_command_futures;

    QPushButton* m_generateReportBtn = nullptr;  ///< Owned by layout hierarchy

    // All widget pointers below are owned by the Qt parent/layout hierarchy.
    // They are destroyed automatically when this panel is destroyed.

    // -- Adapter UI --
    QWidget* m_adapterWidget = nullptr;
    QTableWidget* m_adapterTable = nullptr;
    ui::ViewEmptyState* m_adapterEmptyState = nullptr;  ///< Empty/loading overlay (R5-G20-7)
    QLabel* m_detailIdentity = nullptr;                 ///< Name / Description / MAC
    QLabel* m_detailAddressing = nullptr;               ///< IPv4 / IPv6
    QLabel* m_detailGatewayDns = nullptr;               ///< Gateways / DNS
    QLabel* m_detailStatus = nullptr;                   ///< DHCP / Speed / Status
    QPushButton* m_refreshBtn = nullptr;
    QPushButton* m_copyConfigBtn = nullptr;
    QPushButton* m_backupEthernetBtn = nullptr;
    QPushButton* m_restoreEthernetBtn = nullptr;
    QPushButton* m_resetNetworkBtn = nullptr;

    // -- Tool Tabs --
    QTabWidget* m_toolTabs = nullptr;

    // -- Ping UI --
    QLineEdit* m_pingTarget = nullptr;
    QSpinBox* m_pingCount = nullptr;
    QSpinBox* m_pingTimeout = nullptr;
    QSpinBox* m_pingInterval = nullptr;
    QSpinBox* m_pingPacketSize = nullptr;
    QTableWidget* m_pingTable = nullptr;
    ui::ViewEmptyState* m_pingEmptyState = nullptr;  ///< Empty/loading overlay (R5-G20-7)
    QLabel* m_pingStatsLabel = nullptr;
    QPushButton* m_pingStartBtn = nullptr;
    QPushButton* m_pingStopBtn = nullptr;

    // -- Traceroute UI --
    QLineEdit* m_traceTarget = nullptr;
    QSpinBox* m_traceMaxHops = nullptr;
    QTableWidget* m_traceTable = nullptr;
    ui::ViewEmptyState* m_traceEmptyState = nullptr;  ///< Empty/loading overlay (R5-G20-7)
    QLabel* m_traceStatusLabel = nullptr;
    QPushButton* m_traceStartBtn = nullptr;
    QPushButton* m_traceStopBtn = nullptr;

    // -- MTR UI --
    QLineEdit* m_mtrTarget = nullptr;
    QSpinBox* m_mtrCycles = nullptr;
    QTableWidget* m_mtrTable = nullptr;
    ui::ViewEmptyState* m_mtrEmptyState = nullptr;  ///< Empty/loading overlay (R5-G20-7)
    QLabel* m_mtrStatusLabel = nullptr;
    QPushButton* m_mtrStartBtn = nullptr;
    QPushButton* m_mtrStopBtn = nullptr;

    // -- DNS UI --
    QLineEdit* m_dnsHostname = nullptr;
    QComboBox* m_dnsRecordType = nullptr;
    QComboBox* m_dnsServer = nullptr;
    QTableWidget* m_dnsTable = nullptr;
    ui::ViewEmptyState* m_dnsEmptyState = nullptr;  ///< Empty/loading overlay (R5-G20-7)
    QLabel* m_dnsStatusLabel = nullptr;
    QPushButton* m_dnsQueryBtn = nullptr;           ///< Owned by layout hierarchy
    QPushButton* m_dnsReverseBtn = nullptr;         ///< Owned by layout hierarchy
    QPushButton* m_dnsCompareBtn = nullptr;         ///< Owned by layout hierarchy
    QPushButton* m_dnsFlushBtn = nullptr;           ///< Owned by layout hierarchy

    // -- Port Scanner UI --
    QLineEdit* m_portTarget = nullptr;
    QComboBox* m_portPreset = nullptr;
    QLineEdit* m_portCustomRange = nullptr;
    QSpinBox* m_portTimeout = nullptr;
    QSpinBox* m_portConcurrent = nullptr;
    QCheckBox* m_portBannerGrab = nullptr;
    QTableWidget* m_portTable = nullptr;
    ui::ViewEmptyState* m_portEmptyState = nullptr;  ///< Empty/loading overlay (R5-G20-7)
    QProgressBar* m_portProgress = nullptr;
    QLabel* m_portSummaryLabel = nullptr;
    QPushButton* m_portStartBtn = nullptr;
    QPushButton* m_portStopBtn = nullptr;

    // -- Bandwidth UI --
    QLineEdit* m_bwServerAddr = nullptr;
    QSpinBox* m_bwPort = nullptr;
    QSpinBox* m_bwDuration = nullptr;
    QSpinBox* m_bwStreams = nullptr;
    QCheckBox* m_bwBidirectional = nullptr;
    QLabel* m_bwResultLabel = nullptr;
    QPushButton* m_bwTestBtn = nullptr;
    QPushButton* m_bwStopBtn = nullptr;      ///< Cancels the iPerf3 bandwidth test (R5-G20-2)
    QComboBox* m_bwListenAddress = nullptr;  ///< the adapter address the iPerf3 server binds
    QPushButton* m_bwServerStartBtn = nullptr;
    QPushButton* m_bwServerStopBtn = nullptr;
    QLabel* m_bwServerStatus = nullptr;
    /// What the server measured for the last test it served; hidden until one is served.
    QLabel* m_bw_served_result = nullptr;
    QLabel* m_httpSpeedLabel = nullptr;
    QPushButton* m_httpSpeedBtn = nullptr;      ///< Owned by layout hierarchy
    QPushButton* m_httpSpeedStopBtn = nullptr;  ///< Cancels the HTTP speed test (R5-G20-2)

    // -- WiFi UI --
    QTableWidget* m_wifiTable = nullptr;
    ui::ViewEmptyState* m_wifiEmptyState = nullptr;  ///< Empty/loading overlay (R5-G20-7)
    QLabel* m_wifiChannelLabel = nullptr;
    QPushButton* m_wifiScanBtn = nullptr;
    /// The running Wi-Fi scan reported an error, so an empty list does not mean no networks.
    bool m_wifiScanFailed = false;
    QPushButton* m_wifiContBtn = nullptr;
    QPushButton* m_wifiStopBtn = nullptr;

    // -- Connection UI --
    QTableWidget* m_connTable = nullptr;
    ui::ViewEmptyState* m_connEmptyState = nullptr;  ///< Empty/loading overlay (R5-G20-7)
    QCheckBox* m_connShowTcp = nullptr;
    QCheckBox* m_connShowUdp = nullptr;
    QLineEdit* m_connProcessFilter = nullptr;
    QSpinBox* m_connRefreshRate = nullptr;
    QLabel* m_connSummaryLabel = nullptr;
    QPushButton* m_connStartBtn = nullptr;
    QPushButton* m_connStopBtn = nullptr;

    // -- Firewall UI --
    QTableWidget* m_fwRuleTable = nullptr;
    ui::ViewEmptyState* m_fwRuleEmptyState = nullptr;  ///< Empty/loading overlay (R5-G20-7)
    QLineEdit* m_fwSearchBox = nullptr;
    QComboBox* m_fwDirFilter = nullptr;
    QComboBox* m_fwActionFilter = nullptr;
    QLabel* m_fwSummaryLabel = nullptr;
    QPushButton* m_fwAuditBtn = nullptr;  ///< Owned by layout hierarchy
    QTextEdit* m_fwConflictText = nullptr;
    QTextEdit* m_fwGapText = nullptr;
    QVector<FirewallRule> m_cachedFwRules;  ///< Cached for local filtering

    void filterFirewallRules();
    void populateFirewallTable(const QVector<FirewallRule>& filtered);

    // -- Shares UI --
    QLineEdit* m_shareHostname = nullptr;
    QTableWidget* m_shareTable = nullptr;
    ui::ViewEmptyState* m_shareEmptyState = nullptr;  ///< Empty/loading overlay (R5-G20-7)
    QPushButton* m_shareDiscoverBtn = nullptr;        ///< Owned by layout hierarchy

    // -- LAN Transfer UI --
    QLineEdit* m_lanTarget = nullptr;
    QSpinBox* m_lanPort = nullptr;
    QComboBox* m_lanListenAddress = nullptr;  ///< the adapter address the LAN server binds
    QSpinBox* m_lanDuration = nullptr;
    QSpinBox* m_lanBlockSize = nullptr;
    QLabel* m_lanResultLabel = nullptr;
    QPushButton* m_lanTestBtn = nullptr;
    QPushButton* m_lanServerStartBtn = nullptr;
    QPushButton* m_lanServerStopBtn = nullptr;
    QLabel* m_lanServerStatus = nullptr;

    // Cached data for UI
    QVector<NetworkAdapterInfo> m_adapters;
};

}  // namespace sak

static_assert(!std::is_copy_constructible_v<sak::NetworkDiagnosticPanel>,
              "NetworkDiagnosticPanel must not be copyable.");
