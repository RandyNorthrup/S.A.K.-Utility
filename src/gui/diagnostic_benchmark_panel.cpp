// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file diagnostic_benchmark_panel.cpp
/// @brief UI panel implementation for diagnostics, benchmarking, and reporting

#include "sak/diagnostic_benchmark_panel.h"

#include "sak/action_constants.h"
#include "sak/detachable_log_window.h"
#include "sak/diagnostic_controller.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/message_box_helpers.h"
#include "sak/running_operations.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"
#include "sak/widget_helpers.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTextEdit>
#include <QVBoxLayout>

#include <array>
#include <iterator>
#include <utility>

namespace sak {

namespace {

/// This panel's owner token on the application's shared quick-action controller.
constexpr auto kQuickActionOwner = "diagnostics";
constexpr auto kInventoryReportName = "System Inventory Report";
constexpr int kDiagnosticLabelColumnWidth = 100;
constexpr int kDiagnosticValueColumnWidth = 60;
constexpr int kBenchmarkDriveComboMinWidth = 300;
constexpr int kReportNotesMaxHeight = 60;
constexpr int kCpuScoreMax = 3000;
constexpr int kBenchmarkScoreMax = 2000;
constexpr int kFontWeightSemibold = 600;
constexpr int kStressDurationMaxMinutes = 1440;
constexpr int kStressDurationDefaultMinutes = 10;
constexpr ushort kDegreeSymbol = 0x00B0;
constexpr int kStressThermalMinC = 60;
constexpr int kStressThermalMaxC = 110;
constexpr int kStressThermalDefaultC = 95;
constexpr int kCpuThermalMaxC = 100;
constexpr int kGpuThermalMaxC = 100;
constexpr int kDiskThermalMaxC = 70;
constexpr int kProgressMaximum = 100;

// Debug-level phase timing, the same in every run mode: it was a smoke-only info line with a
// flush, added while hunting the startup freeze.
void logDiagnosticStartupPhase(QElapsedTimer* timer, const char* phase) {
    logDebug("DiagnosticBenchmarkPanel startup: {} took {} ms", phase, timer->restart());
}

}  // namespace

// ============================================================================
// Construction / Destruction
// ============================================================================

DiagnosticBenchmarkPanel::DiagnosticBenchmarkPanel(QuickActionController& quick_actions,
                                                   QWidget* parent)
    : QWidget(parent)
    , m_controller(std::make_unique<DiagnosticController>(this))
    , m_quick_actions(quick_actions) {
    logDebug("DiagnosticBenchmarkPanel: constructing");
    setupUi();
    connectController();
    createQuickActions();
    // No thermal polling here: it starts when the panel is shown and stops when it is hidden
    // (showEvent/hideEvent), in every run mode. It used to start at construction and poll every
    // 2 s until exit, hidden or not -- except under smoke and audit, which therefore never ran it.
    logDebug("DiagnosticBenchmarkPanel: constructed");
}

void DiagnosticBenchmarkPanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    // The readout is on screen: poll (off-thread) at the readout cadence.
    m_controller->startThermalMonitoring(kThermalReadoutPollIntervalMs);
}

void DiagnosticBenchmarkPanel::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    // Another tab, a minimized window or teardown: nobody is reading the sensors.
    m_controller->stopThermalMonitoring();
}

DiagnosticBenchmarkPanel::~DiagnosticBenchmarkPanel() {
    m_controller->cancelCurrent();
    m_controller->stopThermalMonitoring();
}

// ============================================================================
// UI Construction
// ============================================================================

void DiagnosticBenchmarkPanel::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    QElapsedTimer phase_timer;
    phase_timer.start();
    auto* root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(sak::ui::kMarginMedium,
                                    sak::ui::kMarginMedium,
                                    sak::ui::kMarginMedium,
                                    sak::ui::kMarginMedium);
    root_layout->setSpacing(sak::ui::kSpacingDefault);

    // Dynamic panel header -- updates when sub-tab changes
    m_headerWidgets = sak::createDynamicPanelHeader(
        this,
        QStringLiteral(":/icons/icons/panel_diagnostic.svg"),
        tr("Diagnostics"),
        tr("Hardware inventory, SMART analysis, and thermal monitoring"),
        root_layout);
    logDiagnosticStartupPhase(&phase_timer, "panel header");

    // Tabbed content -- Diagnostics tab and Benchmark tab
    m_tabs = new QTabWidget(this);
    setAccessible(m_tabs,
                  tr("Diagnostics and benchmarks tabs"),
                  tr("Switch between system diagnostics and benchmark tools"));
    // Finalize the empty parent chain before child sections are populated.
    root_layout->addWidget(m_tabs, 1);
    logDiagnosticStartupPhase(&phase_timer, "empty tab layout attachment");
    auto* diagnostics = createDiagnosticsTab();
    logDiagnosticStartupPhase(&phase_timer, "diagnostics tab content");
    m_tabs->addTab(diagnostics, tr("Diagnostics"));
    logDiagnosticStartupPhase(&phase_timer, "diagnostics tab insertion");
    createBenchmarkTab();
    logDiagnosticStartupPhase(&phase_timer, "benchmarks tab content");

    // Update header when sub-tab changes
    connect(m_tabs, &QTabWidget::currentChanged, this, [this](int index) {
        struct TabMeta {
            const char* icon;
            const char* title;
            const char* subtitle;
        };
        static constexpr auto kTabs = std::to_array<TabMeta>({
            {
                .icon = ":/icons/icons/panel_diagnostic.svg",
                .title = "Diagnostics",
                .subtitle = "Hardware inventory, SMART analysis, and thermal monitoring",
            },
            {
                .icon = ":/icons/icons/icons8-benchmark.svg",
                .title = "Benchmarks",
                .subtitle = "CPU, disk, and memory benchmarks with stress testing",
            },
        });
        if (index >= 0 && std::cmp_less(index, std::size(kTabs))) {
            const auto& meta = kTabs[index];
            sak::updatePanelHeader(
                m_headerWidgets, QString::fromUtf8(meta.icon), tr(meta.title), tr(meta.subtitle));
        }
    });

    // -- Log Toggle --
    m_logToggle = new sak::LogToggleSwitch(tr("Log"), this);
    sak::addLogFooter(root_layout, m_logToggle);
    logDiagnosticStartupPhase(&phase_timer, "log toggle");
}

// ============================================================================
// Tab Builders
// ============================================================================

QWidget* DiagnosticBenchmarkPanel::createDiagnosticsTab() {
    auto* scroll_area = new QScrollArea(this);
    scroll_area->setWidgetResizable(true);
    scroll_area->setFrameShape(QFrame::NoFrame);

    auto* content_widget = new QWidget(scroll_area);
    auto* layout = new QVBoxLayout(content_widget);
    layout->setContentsMargins(sak::ui::kMarginMedium,
                               sak::ui::kMarginMedium,
                               sak::ui::kMarginMedium,
                               sak::ui::kMarginMedium);
    layout->setSpacing(sak::ui::kSpacingDefault);
    // Adopt the empty content shell before adding descendants: setWidget()
    // re-polishes a populated tree and can block first display for seconds.
    scroll_area->setWidget(content_widget);

    layout->addWidget(createHardwareSection());
    layout->addWidget(createSmartSection());
    layout->addWidget(createThermalSection());
    layout->addWidget(createSystemMaintenanceSection());
    layout->addStretch();

    return scroll_area;
}

void DiagnosticBenchmarkPanel::createBenchmarkTab() {
    QElapsedTimer phase_timer;
    phase_timer.start();
    auto* scroll_area = new QScrollArea(m_tabs);
    scroll_area->setWidgetResizable(true);
    scroll_area->setFrameShape(QFrame::NoFrame);
    m_tabs->addTab(scroll_area, tr("Benchmarks"));
    logDiagnosticStartupPhase(&phase_timer, "empty benchmarks tab insertion");

    auto* content_widget = new QWidget(scroll_area);
    auto* layout = new QVBoxLayout(content_widget);
    layout->setContentsMargins(sak::ui::kMarginMedium,
                               sak::ui::kMarginMedium,
                               sak::ui::kMarginMedium,
                               sak::ui::kMarginMedium);
    layout->setSpacing(sak::ui::kSpacingDefault);
    scroll_area->setWidget(content_widget);
    logDiagnosticStartupPhase(&phase_timer, "benchmark scroll attachment");

    layout->addWidget(createBenchmarkSection());
    logDiagnosticStartupPhase(&phase_timer, "benchmark section");
    layout->addWidget(createStressTestSection());
    logDiagnosticStartupPhase(&phase_timer, "stress section");
    layout->addWidget(createSuiteSection());
    logDiagnosticStartupPhase(&phase_timer, "suite section");
    layout->addWidget(createReportSection());
    logDiagnosticStartupPhase(&phase_timer, "report section");
    layout->addStretch();
}

// ============================================================================
// Section: Hardware Inventory
// ============================================================================

QGroupBox* DiagnosticBenchmarkPanel::createHardwareSection() {
    auto* group = new QGroupBox(tr("Hardware Inventory"), this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone);  // the theme pads a group box (UI standard s2)

    // Key/value labels
    const auto add_info_row = [&](const QString& label_text, QLabel*& value_label) {
        auto* row = new QHBoxLayout();
        auto* key_label = new QLabel(label_text, this);
        key_label->setMinimumWidth(kDiagnosticLabelColumnWidth);
        key_label->setStyleSheet(sak::ui::kFontWeightSemiboldStyle);
        row->addWidget(key_label);

        value_label = new QLabel("--", this);
        value_label->setWordWrap(true);
        row->addWidget(value_label, 1);
        layout->addLayout(row);
    };

    add_info_row(tr("CPU:"), m_hw_cpu_label);
    add_info_row(tr("Memory:"), m_hw_memory_label);
    add_info_row(tr("GPU:"), m_hw_gpu_label);
    add_info_row(tr("Motherboard:"), m_hw_motherboard_label);
    add_info_row(tr("OS:"), m_hw_os_label);
    add_info_row(tr("Uptime:"), m_hw_uptime_label);
    add_info_row(tr("Battery:"), m_hw_battery_label);

    // Buttons
    auto* button_layout = new QHBoxLayout();
    button_layout->addStretch();

    m_hw_rescan_button = new QPushButton(tr("Scan Hardware"), this);
    m_hw_rescan_button->setMinimumWidth(sak::kButtonWidthLarge);
    m_hw_rescan_button->setAccessibleName(QStringLiteral("Scan Hardware"));
    m_hw_rescan_button->setToolTip(QStringLiteral("Scan and display hardware information"));
    m_hw_rescan_button->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    button_layout->addWidget(m_hw_rescan_button);

    m_hw_copy_button = new QPushButton(tr("Copy to Clipboard"), this);
    m_hw_copy_button->setMinimumWidth(sak::kButtonWidthLarge);
    m_hw_copy_button->setAccessibleName(QStringLiteral("Copy to Clipboard"));
    m_hw_copy_button->setAccessibleDescription(QStringLiteral("Copy Hardware Info"));
    m_hw_copy_button->setToolTip(QStringLiteral("Copy hardware inventory to the clipboard"));
    m_hw_copy_button->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    // Nothing to copy until a scan has read the hardware (onHardwareScanComplete).
    m_hw_copy_button->setEnabled(false);
    button_layout->addWidget(m_hw_copy_button);

    layout->addLayout(button_layout);

    connect(m_hw_rescan_button,
            &QPushButton::clicked,
            this,
            &DiagnosticBenchmarkPanel::onRescanHardwareClicked);
    connect(m_hw_copy_button,
            &QPushButton::clicked,
            this,
            &DiagnosticBenchmarkPanel::onCopyInventoryClicked);

    Q_ASSERT(group);
    Q_ASSERT(m_hw_cpu_label);
    return group;
}

// ============================================================================
// Section: SMART Health
// ============================================================================

QGroupBox* DiagnosticBenchmarkPanel::createSmartSection() {
    auto* group = new QGroupBox("Storage Health (S.M.A.R.T.)", this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone);  // the theme pads a group box (UI standard s2)

    // Table
    m_smart_table = new QTableWidget(0, SmartColCount, this);
    m_smart_table->setHorizontalHeaderLabels({"Drive", "Type", "Health", "Temp", "Hours", "Wear"});
    // The drive's name takes the room; Wear, stretched as the last column, took 378 px beside a
    // cut "PhysicalDrive1 (NS-PCNVM..." (review 4, Y8).
    sak::fitColumnsToContents(m_smart_table->horizontalHeader(), SmartColDrive);
    m_smart_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_smart_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_smart_table->setMaximumHeight(sak::kListAreaMaxH);
    m_smart_table->verticalHeader()->setVisible(false);
    m_smart_table->setAccessibleName(QStringLiteral("SMART Health Table"));
    m_smart_table->setToolTip(QStringLiteral("S.M.A.R.T. health data for detected storage drives"));
    layout->addWidget(m_smart_table);

    // Designed empty/loading state (R5-G20-7). QTableWidget's model exists now, so
    // the overlay binds immediately; parented to the table so it self-manages.
    m_smart_empty_state = new sak::ui::ViewEmptyState(m_smart_table,
                                                      tr("No SMART data - click Scan SMART"));

    // Warnings label
    m_smart_warnings_label = new QLabel("", this);
    m_smart_warnings_label->setWordWrap(true);
    m_smart_warnings_label->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorWarning));
    layout->addWidget(m_smart_warnings_label);

    // Button
    auto* button_layout = new QHBoxLayout();
    button_layout->addStretch();
    m_smart_rescan_button = new QPushButton("Scan SMART", this);
    m_smart_rescan_button->setMinimumWidth(sak::kButtonWidthLarge);
    m_smart_rescan_button->setAccessibleName(QStringLiteral("Scan SMART Health"));
    m_smart_rescan_button->setToolTip(
        QStringLiteral("Scan storage drives for S.M.A.R.T. health "
                       "data"));
    m_smart_rescan_button->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    button_layout->addWidget(m_smart_rescan_button);
    layout->addLayout(button_layout);

    connect(m_smart_rescan_button,
            &QPushButton::clicked,
            this,
            &DiagnosticBenchmarkPanel::onRescanSmartClicked);

    return group;
}

// ============================================================================
// Section: Benchmarks
// ============================================================================

QGroupBox* DiagnosticBenchmarkPanel::createBenchmarkSection() {
    auto* group = new QGroupBox("Benchmarks", this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone);  // the theme pads a group box (UI standard s2)

    layout->addWidget(createCpuBenchmarkGroup());
    layout->addWidget(createDiskBenchmarkGroup());
    layout->addWidget(createMemoryBenchmarkGroup());

    // Single shared Stop for the CPU/disk/memory benchmarks (R5-G20-2). Copies the
    // m_suite_cancel_button pattern: danger style, medium width, disabled until a
    // benchmark starts. Clicking it cooperatively stops the running benchmark.
    auto* stop_row = new QHBoxLayout();
    stop_row->addStretch();
    m_benchmark_stop_button = new QPushButton(tr("Stop Benchmark"), this);
    m_benchmark_stop_button->setMinimumWidth(sak::kButtonWidthMedium);
    m_benchmark_stop_button->setEnabled(false);
    m_benchmark_stop_button->setAccessibleName(tr("Stop Benchmark"));
    m_benchmark_stop_button->setToolTip(tr("Stop the running CPU, disk, or memory benchmark"));
    m_benchmark_stop_button->setStyleSheet(sak::ui::kDangerButtonStyle);
    stop_row->addWidget(m_benchmark_stop_button);
    layout->addLayout(stop_row);

    connect(m_cpu_benchmark_button,
            &QPushButton::clicked,
            this,
            &DiagnosticBenchmarkPanel::onRunCpuBenchmarkClicked);
    connect(m_disk_benchmark_button,
            &QPushButton::clicked,
            this,
            &DiagnosticBenchmarkPanel::onRunDiskBenchmarkClicked);
    connect(m_mem_benchmark_button,
            &QPushButton::clicked,
            this,
            &DiagnosticBenchmarkPanel::onRunMemoryBenchmarkClicked);
    connect(m_benchmark_stop_button,
            &QPushButton::clicked,
            this,
            &DiagnosticBenchmarkPanel::onStopBenchmarkClicked);

    return group;
}

namespace {

/// A group's result lines one line apart, as the lines inside one label are: Random 4K's two lines
/// were 17 px apart and the labels around them 23 px (review 5, Z14).
void useResultLinePitch(QVBoxLayout* results) {
    results->setSpacing(sak::ui::kSpacingNone);
    results->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
}

}  // namespace

QGroupBox* DiagnosticBenchmarkPanel::createCpuBenchmarkGroup() {
    auto* cpu_group = new QGroupBox("CPU Benchmark", this);
    auto* cpu_layout = new QVBoxLayout(cpu_group);
    cpu_layout->setContentsMargins(
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone);  // the theme pads a group box (UI standard s2)

    // One result a line, as Disk and Memory list theirs (review 4, Y26).
    auto* cpu_scores = new QVBoxLayout();
    // Each group shows its measurements in the body weight and one "Score:" line in the score
    // style, as Disk and Memory do: CPU's two thread results were drawn as scores and it had no
    // Score line (reviews 2 and 3, F40). The CPU score is the multi-thread result, which the bar
    // below measures against the baseline.
    m_cpu_single_score_label = new QLabel("Single-Thread: --", this);
    cpu_scores->addWidget(m_cpu_single_score_label);

    m_cpu_multi_score_label = new QLabel("Multi-Thread: --", this);
    cpu_scores->addWidget(m_cpu_multi_score_label);
    // The run's measurements are result lines too: under the bar, the empty label held the Run
    // button 32 px below it, against 6 px for Disk and Memory (review 5, Z14). Shown once there
    // is something to show.
    m_cpu_details_label = new QLabel("", this);
    m_cpu_details_label->setWordWrap(true);
    m_cpu_details_label->setStyleSheet(
        sak::ui::textColorAndFontSizeStyle(sak::ui::kColorTextSecondary, sak::ui::kFontSizeStatus));
    m_cpu_details_label->setVisible(false);
    cpu_scores->addWidget(m_cpu_details_label);
    useResultLinePitch(cpu_scores);
    cpu_layout->addLayout(cpu_scores);

    m_cpu_score_label = new QLabel("Score: --", this);
    m_cpu_score_label->setStyleSheet(
        sak::ui::fontWeightAndColorStyle(kFontWeightSemibold, sak::ui::kColorPrimaryDark));
    cpu_layout->addWidget(m_cpu_score_label);

    m_cpu_score_bar = new QProgressBar(this);
    m_cpu_score_bar->setRange(0, kCpuScoreMax);
    m_cpu_score_bar->setValue(0);
    m_cpu_score_bar->setTextVisible(true);
    // The bar is the score against its scale, blank until there is one: it read "Score: 0 /
    // 3000" under "Score: --", and named the baseline again, "980 PRO" beside the line's
    // "Samsung 980 PRO" (review 4, Y26). The Score line names the baseline.
    m_cpu_score_bar->setFormat(QStringLiteral("%v / %m"));
    m_cpu_score_bar->setTextVisible(false);
    m_cpu_score_bar->setAccessibleName(QStringLiteral("CPU Benchmark Score"));
    m_cpu_score_bar->setAccessibleDescription(
        QStringLiteral("Displays the CPU benchmark score out "
                       "of 3000"));
    m_cpu_score_bar->setToolTip(
        QStringLiteral("CPU benchmark score relative to an i5-12400 "
                       "baseline"));
    cpu_layout->addWidget(m_cpu_score_bar);

    auto* cpu_btn_layout = new QHBoxLayout();
    cpu_btn_layout->addStretch();
    m_cpu_benchmark_button = new QPushButton("Run CPU Benchmark", this);
    m_cpu_benchmark_button->setMinimumWidth(sak::kButtonWidthXLarge);
    m_cpu_benchmark_button->setAccessibleName(QStringLiteral("Run CPU Benchmark"));
    m_cpu_benchmark_button->setToolTip(
        QStringLiteral("Run a single and multi-threaded CPU "
                       "performance test"));
    m_cpu_benchmark_button->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    cpu_btn_layout->addWidget(m_cpu_benchmark_button);
    cpu_layout->addLayout(cpu_btn_layout);

    return cpu_group;
}

QGroupBox* DiagnosticBenchmarkPanel::createDiskBenchmarkGroup() {
    auto* disk_group = new QGroupBox("Disk I/O Benchmark", this);
    auto* disk_layout = new QVBoxLayout(disk_group);
    disk_layout->setContentsMargins(
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone);  // the theme pads a group box (UI standard s2)

    auto* drive_row = new QHBoxLayout();
    drive_row->addWidget(new QLabel("Drive:", this));
    m_disk_drive_combo = new QComboBox(this);
    m_disk_drive_combo->setMinimumWidth(kBenchmarkDriveComboMinWidth);
    m_disk_drive_combo->setAccessibleName(QStringLiteral("Benchmark Drive"));
    m_disk_drive_combo->setToolTip(QStringLiteral("Select a drive to benchmark"));
    // The list comes from Scan Hardware; before one has run the box was simply empty (X15).
    m_disk_drive_combo->setPlaceholderText(tr("Run Scan Hardware first"));
    drive_row->addWidget(m_disk_drive_combo);
    drive_row->addStretch();
    disk_layout->addLayout(drive_row);

    auto* disk_results = new QVBoxLayout();
    m_disk_seq_label = new QLabel("Sequential: --", this);
    disk_results->addWidget(m_disk_seq_label);

    m_disk_rand_label = new QLabel("Random 4K: --", this);
    disk_results->addWidget(m_disk_rand_label);

    m_disk_latency_label = new QLabel("Latency: --", this);
    disk_results->addWidget(m_disk_latency_label);
    useResultLinePitch(disk_results);
    disk_layout->addLayout(disk_results);

    m_disk_score_label = new QLabel("Score: --", this);
    m_disk_score_label->setStyleSheet(
        sak::ui::fontWeightAndColorStyle(kFontWeightSemibold, sak::ui::kColorPrimaryDark));
    disk_layout->addWidget(m_disk_score_label);

    m_disk_score_bar = new QProgressBar(this);
    m_disk_score_bar->setRange(0, kBenchmarkScoreMax);
    m_disk_score_bar->setValue(0);
    m_disk_score_bar->setTextVisible(true);
    m_disk_score_bar->setFormat(QStringLiteral("%v / %m"));
    m_disk_score_bar->setTextVisible(false);
    m_disk_score_bar->setAccessibleName(QStringLiteral("Disk Benchmark Score"));
    m_disk_score_bar->setToolTip(
        QStringLiteral("Disk benchmark score relative to a Samsung 980 PRO baseline"));
    disk_layout->addWidget(m_disk_score_bar);

    auto* disk_btn_layout = new QHBoxLayout();
    disk_btn_layout->addStretch();
    m_disk_benchmark_button = new QPushButton("Run Disk Benchmark", this);
    m_disk_benchmark_button->setMinimumWidth(sak::kButtonWidthXLarge);
    m_disk_benchmark_button->setAccessibleName(QStringLiteral("Run Disk Benchmark"));
    m_disk_benchmark_button->setToolTip(
        QStringLiteral("Measure sequential and random I/O "
                       "performance"));
    m_disk_benchmark_button->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    disk_btn_layout->addWidget(m_disk_benchmark_button);
    disk_layout->addLayout(disk_btn_layout);

    return disk_group;
}

QGroupBox* DiagnosticBenchmarkPanel::createMemoryBenchmarkGroup() {
    auto* mem_group = new QGroupBox("Memory Benchmark", this);
    auto* mem_layout = new QVBoxLayout(mem_group);
    mem_layout->setContentsMargins(
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone);  // the theme pads a group box (UI standard s2)

    auto* mem_results = new QVBoxLayout();
    m_mem_bandwidth_label = new QLabel("Bandwidth: --", this);
    mem_results->addWidget(m_mem_bandwidth_label);

    m_mem_latency_label = new QLabel("Random Latency: --", this);
    mem_results->addWidget(m_mem_latency_label);
    useResultLinePitch(mem_results);
    mem_layout->addLayout(mem_results);

    m_mem_score_label = new QLabel("Score: --", this);
    m_mem_score_label->setStyleSheet(
        sak::ui::fontWeightAndColorStyle(kFontWeightSemibold, sak::ui::kColorPrimaryDark));
    mem_layout->addWidget(m_mem_score_label);

    m_mem_score_bar = new QProgressBar(this);
    m_mem_score_bar->setRange(0, kBenchmarkScoreMax);
    m_mem_score_bar->setValue(0);
    m_mem_score_bar->setTextVisible(true);
    m_mem_score_bar->setFormat(QStringLiteral("%v / %m"));
    m_mem_score_bar->setTextVisible(false);
    m_mem_score_bar->setAccessibleName(QStringLiteral("Memory Benchmark Score"));
    m_mem_score_bar->setToolTip(
        QStringLiteral("Memory benchmark score relative to a DDR4-3200 baseline"));
    mem_layout->addWidget(m_mem_score_bar);

    auto* mem_btn_layout = new QHBoxLayout();
    mem_btn_layout->addStretch();
    m_mem_benchmark_button = new QPushButton("Run Memory Benchmark", this);
    m_mem_benchmark_button->setMinimumWidth(sak::kButtonWidthXLarge);
    m_mem_benchmark_button->setAccessibleName(QStringLiteral("Run Memory Benchmark"));
    m_mem_benchmark_button->setToolTip(QStringLiteral("Measure memory bandwidth and latency"));
    m_mem_benchmark_button->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    mem_btn_layout->addWidget(m_mem_benchmark_button);
    mem_layout->addLayout(mem_btn_layout);

    return mem_group;
}


// ============================================================================
// Section: Stress Test
// ============================================================================

QGroupBox* DiagnosticBenchmarkPanel::createStressTestSection() {
    auto* group = new QGroupBox("Stress Testing", this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone);  // the theme pads a group box (UI standard s2)

    // Configuration row
    layout->addLayout(createStressConfigRow());

    // Status: hidden until a stress test starts, then the run's state and, once it ends, its
    // result. No idle "Not Running" line (owner, 2026-11-19).
    m_stress_status_label = new QLabel(this);
    m_stress_status_label->setObjectName(QStringLiteral("diagnosticStressStatusLabel"));
    m_stress_status_label->setStyleSheet(
        sak::ui::fontWeightAndColorStyle(kFontWeightSemibold, sak::ui::kColorTextHeading));
    m_stress_status_label->setVisible(false);
    layout->addWidget(m_stress_status_label);

    // Live stats row
    auto* stats_row = new QHBoxLayout();
    m_stress_elapsed_label = new QLabel("", this);
    stats_row->addWidget(m_stress_elapsed_label);

    m_stress_temp_label = new QLabel("", this);
    stats_row->addWidget(m_stress_temp_label);

    m_stress_errors_label = new QLabel("", this);
    stats_row->addWidget(m_stress_errors_label);

    stats_row->addStretch();
    layout->addLayout(stats_row);

    // Buttons
    layout->addLayout(createStressButtonRow());

    return group;
}

QHBoxLayout* DiagnosticBenchmarkPanel::createStressConfigRow() {
    auto* config_row = new QHBoxLayout();
    config_row->addWidget(new QLabel("Components:", this));

    m_stress_cpu_check = new QCheckBox("CPU", this);
    m_stress_cpu_check->setChecked(true);
    m_stress_cpu_check->setAccessibleName(QStringLiteral("Stress Test CPU"));
    m_stress_cpu_check->setToolTip(QStringLiteral("Include CPU in the stress test"));
    config_row->addWidget(m_stress_cpu_check);

    m_stress_memory_check = new QCheckBox("Memory", this);
    m_stress_memory_check->setChecked(true);
    m_stress_memory_check->setAccessibleName(QStringLiteral("Stress Test Memory"));
    m_stress_memory_check->setToolTip(QStringLiteral("Include memory in the stress test"));
    config_row->addWidget(m_stress_memory_check);

    m_stress_disk_check = new QCheckBox("Disk", this);
    m_stress_disk_check->setAccessibleName(QStringLiteral("Stress Test Disk"));
    m_stress_disk_check->setToolTip(QStringLiteral("Include disk I/O in the stress test"));
    config_row->addWidget(m_stress_disk_check);

    m_stress_gpu_check = new QCheckBox("GPU", this);
    m_stress_gpu_check->setAccessibleName(QStringLiteral("Stress Test GPU"));
    m_stress_gpu_check->setToolTip(QStringLiteral("Include GPU compute in the stress test"));
    config_row->addWidget(m_stress_gpu_check);

    config_row->addSpacing(sak::ui::kMarginXLarge);
    config_row->addWidget(new QLabel("Duration (min):", this));
    m_stress_duration_spin = new QSpinBox(this);
    m_stress_duration_spin->setRange(1, kStressDurationMaxMinutes);
    m_stress_duration_spin->setValue(kStressDurationDefaultMinutes);
    m_stress_duration_spin->setAccessibleName(QStringLiteral("Stress Duration"));
    m_stress_duration_spin->setToolTip(QStringLiteral("Duration of the stress test in minutes"));
    config_row->addWidget(m_stress_duration_spin);

    config_row->addSpacing(sak::ui::kMarginXLarge);
    config_row->addWidget(
        new QLabel(QString("Thermal Limit (%1C):").arg(QChar(kDegreeSymbol)), this));
    m_stress_thermal_limit_spin = new QSpinBox(this);
    m_stress_thermal_limit_spin->setRange(kStressThermalMinC, kStressThermalMaxC);
    m_stress_thermal_limit_spin->setValue(kStressThermalDefaultC);
    m_stress_thermal_limit_spin->setAccessibleName(QStringLiteral("Thermal Limit"));
    m_stress_thermal_limit_spin->setToolTip(
        QStringLiteral("If the CPU reaches this temperature the stress test stops and reports "
                       "FAILED. Only the CPU is watched, and only if it has a readable sensor."));
    config_row->addWidget(m_stress_thermal_limit_spin);

    config_row->addStretch();
    return config_row;
}

QHBoxLayout* DiagnosticBenchmarkPanel::createStressButtonRow() {
    auto* button_layout = new QHBoxLayout();
    button_layout->addStretch();

    m_stress_start_button = new QPushButton("Start Stress Test", this);
    m_stress_start_button->setMinimumWidth(sak::kButtonWidthLarge);
    m_stress_start_button->setAccessibleName(QStringLiteral("Start Stress Test"));
    m_stress_start_button->setToolTip(QStringLiteral("Begin the hardware stress test"));
    m_stress_start_button->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    button_layout->addWidget(m_stress_start_button);

    m_stress_stop_button = new QPushButton("Stop Stress Test", this);
    m_stress_stop_button->setMinimumWidth(sak::kButtonWidthLarge);
    m_stress_stop_button->setEnabled(false);
    m_stress_stop_button->setAccessibleName(QStringLiteral("Stop Stress Test"));
    m_stress_stop_button->setToolTip(QStringLiteral("Stop the running stress test"));
    m_stress_stop_button->setStyleSheet(sak::ui::kDangerButtonStyle);
    button_layout->addWidget(m_stress_stop_button);

    connect(m_stress_start_button,
            &QPushButton::clicked,
            this,
            &DiagnosticBenchmarkPanel::onStartStressTestClicked);
    connect(m_stress_stop_button,
            &QPushButton::clicked,
            this,
            &DiagnosticBenchmarkPanel::onStopStressTestClicked);

    return button_layout;
}

// ============================================================================
// Section: Thermal Monitor
// ============================================================================

QGroupBox* DiagnosticBenchmarkPanel::createThermalSection() {
    auto* group = new QGroupBox(tr("Thermal Monitor"), this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone);  // the theme pads a group box (UI standard s2)

    const auto add_thermal_row =
        [&](const QString& name, QLabel*& label, QProgressBar*& bar, int max_temp) {
            auto* row = new QHBoxLayout();
            auto* name_label = new QLabel(name, this);
            name_label->setMinimumWidth(kDiagnosticLabelColumnWidth);
            name_label->setStyleSheet(sak::ui::kFontWeightSemiboldStyle);
            row->addWidget(name_label);

            // N/A until a sensor answers: "0 C" read as a measurement.
            label = new QLabel(tr("N/A"), this);
            label->setFixedWidth(kDiagnosticValueColumnWidth);
            row->addWidget(label);

            bar = new QProgressBar(this);
            bar->setRange(0, max_temp);
            bar->setValue(0);
            bar->setTextVisible(true);
            bar->setFormat(tr("N/A"));
            bar->setAccessibleName(name.chopped(1) + QStringLiteral(" Temperature"));
            bar->setAccessibleDescription(
                QStringLiteral("Current temperature reading in degrees "
                               "Celsius"));
            bar->setToolTip(QStringLiteral("Current temperature for this component"));
            row->addWidget(bar, 1);

            layout->addLayout(row);
        };

    add_thermal_row("CPU:", m_thermal_cpu_label, m_thermal_cpu_bar, kCpuThermalMaxC);
    add_thermal_row("GPU:", m_thermal_gpu_label, m_thermal_gpu_bar, kGpuThermalMaxC);
    add_thermal_row("Hottest disk:", m_thermal_disk_label, m_thermal_disk_bar, kDiskThermalMaxC);

    return group;
}

// ============================================================================
// Section: Full Suite
// ============================================================================

void DiagnosticBenchmarkPanel::createSuiteStepLabels(QVBoxLayout* layout) {
    static constexpr std::array<const char*, kSuiteStepCount> kSuiteStepNames = {
        "Hardware Inventory",
        "SMART Disk Health",
        "CPU Benchmark",
        "Disk I/O Benchmark",
        "Memory Benchmark",
        "Stress Test",
        "Aggregate Results",
    };
    // The marks are glyphs of different widths (a check mark is wider than a circle), so they get
    // a column of their own, as wide as the widest, and every name starts at one place.
    const QFontMetrics metrics(font());
    int mark_width = 0;
    for (const char16_t mark :
         {kSuitePendingMark, kSuiteRunningMark, kSuiteDoneMark, kSuiteSkippedMark}) {
        mark_width = std::max(mark_width, metrics.horizontalAdvance(QChar(mark)));
    }
    mark_width += sak::ui::kSpacingSmall + sak::ui::kSpacingSmall;  // either side
    for (int i = 0; i < kSuiteStepCount; ++i) {
        m_suite_step_names[i] = QString::fromLatin1(kSuiteStepNames[i]);
        auto* row = new QHBoxLayout();
        row->setSpacing(sak::ui::kSpacingSmall);
        m_suite_step_marks[i] = new QLabel(this);
        m_suite_step_marks[i]->setObjectName(QStringLiteral("suiteStepMark"));
        m_suite_step_marks[i]->setAlignment(Qt::AlignCenter);
        m_suite_step_marks[i]->setFixedWidth(mark_width);
        m_suite_step_labels[i] = new QLabel(this);
        m_suite_step_labels[i]->setObjectName(QStringLiteral("suiteStepName"));
        row->addWidget(m_suite_step_marks[i]);
        row->addWidget(m_suite_step_labels[i], 1);
        layout->addLayout(row);
        showSuiteStep(i,
                      kSuitePendingMark,
                      m_suite_step_names[i],
                      sak::ui::textColorStyle(sak::ui::kColorTextDisabled));
    }
}

void DiagnosticBenchmarkPanel::showSuiteStep(int step,
                                             char16_t mark,
                                             const QString& text,
                                             const QString& style) {
    m_suite_step_marks[step]->setText(QString(QChar(mark)));
    m_suite_step_marks[step]->setStyleSheet(style);
    m_suite_step_labels[step]->setText(text);
    m_suite_step_labels[step]->setStyleSheet(style);
}

QHBoxLayout* DiagnosticBenchmarkPanel::createSuiteButtonRow() {
    auto* button_layout = new QHBoxLayout();
    button_layout->addStretch();

    m_suite_run_button = new QPushButton("Run Full Suite", this);
    m_suite_run_button->setMinimumWidth(sak::kButtonWidthLarge);
    m_suite_run_button->setAccessibleName(QStringLiteral("Run Full Suite"));
    m_suite_run_button->setToolTip(
        QStringLiteral("Run the complete diagnostic and benchmark suite"));
    m_suite_run_button->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    button_layout->addWidget(m_suite_run_button);

    m_suite_cancel_button = new QPushButton("Cancel Suite", this);
    m_suite_cancel_button->setMinimumWidth(sak::kButtonWidthMedium);
    m_suite_cancel_button->setEnabled(false);
    m_suite_cancel_button->setAccessibleName(QStringLiteral("Cancel Suite"));
    m_suite_cancel_button->setToolTip(QStringLiteral("Cancel the running diagnostic suite"));
    m_suite_cancel_button->setStyleSheet(sak::ui::kDangerButtonStyle);
    button_layout->addWidget(m_suite_cancel_button);

    m_suite_skip_button = new QPushButton("Skip Step", this);
    m_suite_skip_button->setMinimumWidth(sak::kButtonWidthSmall);
    m_suite_skip_button->setEnabled(false);
    m_suite_skip_button->setAccessibleName(QStringLiteral("Skip Step"));
    m_suite_skip_button->setAccessibleDescription(QStringLiteral("Skip Suite Step"));
    m_suite_skip_button->setToolTip(QStringLiteral("Skip the current step in the suite"));
    m_suite_skip_button->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    button_layout->addWidget(m_suite_skip_button);

    return button_layout;
}

void DiagnosticBenchmarkPanel::connectSuiteButtons() {
    connect(m_suite_run_button,
            &QPushButton::clicked,
            this,
            &DiagnosticBenchmarkPanel::onRunFullSuiteClicked);
    connect(m_suite_cancel_button,
            &QPushButton::clicked,
            this,
            &DiagnosticBenchmarkPanel::onCancelSuiteClicked);
    connect(m_suite_skip_button,
            &QPushButton::clicked,
            this,
            &DiagnosticBenchmarkPanel::onSkipStepClicked);
}

QGroupBox* DiagnosticBenchmarkPanel::createSuiteSection() {
    auto* group = new QGroupBox("Full Diagnostic Suite", this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone);  // the theme pads a group box (UI standard s2)

    createSuiteStepLabels(layout);

    // Hidden until the suite starts, then its progress and, once it ends, how it ended. No idle
    // "Suite not started" line (owner, 2026-11-19).
    m_suite_status_label = new QLabel(this);
    m_suite_status_label->setObjectName(QStringLiteral("diagnosticSuiteStatusLabel"));
    m_suite_status_label->setStyleSheet(
        sak::ui::fontWeightAndColorStyle(kFontWeightSemibold, sak::ui::kColorTextHeading));
    m_suite_status_label->setVisible(false);
    layout->addWidget(m_suite_status_label);

    layout->addLayout(createSuiteButtonRow());
    connectSuiteButtons();

    return group;
}

// ============================================================================
// Section: Report
// ============================================================================

QGroupBox* DiagnosticBenchmarkPanel::createReportSection() {
    auto* group = new QGroupBox("Scan Report", this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone);  // the theme pads a group box (UI standard s2)

    createReportInfoFields(layout);
    createReportExportButtons(layout);

    return group;
}

void DiagnosticBenchmarkPanel::createReportInfoFields(QVBoxLayout* layout) {
    // Technician / Ticket row
    auto* info_row = new QHBoxLayout();
    auto* technician_label = new QLabel("Technician:", this);
    info_row->addWidget(technician_label);
    m_report_technician_edit = new QLineEdit(this);
    m_report_technician_edit->setPlaceholderText("Name");
    m_report_technician_edit->setAccessibleName(QStringLiteral("Technician Name"));
    m_report_technician_edit->setToolTip(
        QStringLiteral("Name of the technician generating the "
                       "report"));
    info_row->addWidget(m_report_technician_edit);

    info_row->addSpacing(sak::ui::kMarginXLarge);
    info_row->addWidget(new QLabel("Ticket #:", this));
    m_report_ticket_edit = new QLineEdit(this);
    m_report_ticket_edit->setPlaceholderText("Ticket number");
    m_report_ticket_edit->setAccessibleName(QStringLiteral("Ticket Number"));
    m_report_ticket_edit->setToolTip(QStringLiteral("Ticket or work order number for the report"));
    info_row->addWidget(m_report_ticket_edit);

    layout->addLayout(info_row);

    // Notes
    auto* notes_row = new QHBoxLayout();
    auto* notes_label = new QLabel("Notes:", this);
    // Technician and Notes start their fields at one edge (Notes' field began 24 px left of the
    // other, review 2, S17); Notes sits beside its box's first line.
    alignLabelColumn({technician_label, notes_label});
    notes_row->addWidget(notes_label, 0, Qt::AlignTop);
    m_report_notes_edit = new QTextEdit(this);
    m_report_notes_edit->setMaximumHeight(kReportNotesMaxHeight);
    m_report_notes_edit->setPlaceholderText("Additional notes for the report...");
    m_report_notes_edit->setAccessibleName(QStringLiteral("Diagnostic report notes"));
    notes_row->addWidget(m_report_notes_edit);
    layout->addLayout(notes_row);
}

void DiagnosticBenchmarkPanel::createReportExportButtons(QVBoxLayout* layout) {
    auto* export_layout = new QHBoxLayout();
    export_layout->addStretch();

    m_report_html_button = new QPushButton("Export Scan Report", this);
    m_report_html_button->setMinimumWidth(sak::kButtonWidthXLarge);
    m_report_html_button->setAccessibleName(QStringLiteral("Export Scan Report"));
    m_report_html_button->setToolTip(
        QStringLiteral("Save the results of the scans run here as a formatted HTML report"));
    m_report_html_button->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    export_layout->addWidget(m_report_html_button);

    m_report_json_button = new QPushButton("Export JSON", this);
    m_report_json_button->setMinimumWidth(sak::kButtonWidthMedium);
    m_report_json_button->setAccessibleName(QStringLiteral("Export JSON"));
    m_report_json_button->setAccessibleDescription(QStringLiteral("Export Scan Report as JSON"));
    m_report_json_button->setToolTip(QStringLiteral("Save the scan results as a JSON file"));
    m_report_json_button->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    export_layout->addWidget(m_report_json_button);

    m_report_csv_button = new QPushButton("Export CSV", this);
    m_report_csv_button->setMinimumWidth(sak::kButtonWidthMedium);
    m_report_csv_button->setAccessibleName(QStringLiteral("Export CSV"));
    m_report_csv_button->setAccessibleDescription(QStringLiteral("Export Scan Report as CSV"));
    m_report_csv_button->setToolTip(QStringLiteral("Save the scan results as a CSV file"));
    m_report_csv_button->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    export_layout->addWidget(m_report_csv_button);

    layout->addLayout(export_layout);

    connect(m_report_html_button,
            &QPushButton::clicked,
            this,
            &DiagnosticBenchmarkPanel::onGenerateReportClicked,
            Qt::QueuedConnection);
    connect(
        m_report_json_button,
        &QPushButton::clicked,
        this,
        [this] {
            const auto dir = QFileDialog::getExistingDirectory(this, "Select Output Directory");
            if (!dir.isEmpty()) {
                m_controller->generateReport(dir,
                                             m_report_technician_edit->text(),
                                             m_report_ticket_edit->text(),
                                             m_report_notes_edit->toPlainText(),
                                             "json");
            }
        },
        Qt::QueuedConnection);
    connect(
        m_report_csv_button,
        &QPushButton::clicked,
        this,
        [this] {
            const auto dir = QFileDialog::getExistingDirectory(this, "Select Output Directory");
            if (!dir.isEmpty()) {
                m_controller->generateReport(dir,
                                             m_report_technician_edit->text(),
                                             m_report_ticket_edit->text(),
                                             m_report_notes_edit->toPlainText(),
                                             "csv");
            }
        },
        Qt::QueuedConnection);
}

// ============================================================================
// Controller Signal Connections
// ============================================================================

void DiagnosticBenchmarkPanel::connectController() {
    Q_ASSERT(m_controller);
    connectHardwareSignals();
    connectBenchmarkSignals();
    connectSuiteSignals();
    connectStatusSignals();
}

void DiagnosticBenchmarkPanel::connectHardwareSignals() {
    connect(m_controller.get(),
            &DiagnosticController::hardwareScanComplete,
            this,
            &DiagnosticBenchmarkPanel::onHardwareScanComplete);
    connect(m_controller.get(),
            &DiagnosticController::smartAnalysisComplete,
            this,
            &DiagnosticBenchmarkPanel::onSmartAnalysisComplete);
    connect(m_controller.get(),
            &DiagnosticController::thermalSensorStatusesUpdated,
            this,
            [this](const QStringList& statuses) { m_thermal_statuses = statuses; });
    connect(m_controller.get(),
            &DiagnosticController::thermalReadingsUpdated,
            this,
            &DiagnosticBenchmarkPanel::onThermalReadingsUpdated);
}

void DiagnosticBenchmarkPanel::connectBenchmarkSignals() {
    connect(m_controller.get(),
            &DiagnosticController::cpuBenchmarkComplete,
            this,
            &DiagnosticBenchmarkPanel::onCpuBenchmarkComplete);
    connect(m_controller.get(),
            &DiagnosticController::diskBenchmarkComplete,
            this,
            &DiagnosticBenchmarkPanel::onDiskBenchmarkComplete);
    connect(m_controller.get(),
            &DiagnosticController::memoryBenchmarkComplete,
            this,
            &DiagnosticBenchmarkPanel::onMemoryBenchmarkComplete);

    // Stress test
    connect(m_controller.get(),
            &DiagnosticController::stressTestComplete,
            this,
            &DiagnosticBenchmarkPanel::onStressTestComplete);
    connect(m_controller.get(),
            &DiagnosticController::stressTestStatus,
            this,
            &DiagnosticBenchmarkPanel::onStressTestStatus);
}

void DiagnosticBenchmarkPanel::connectSuiteSignals() {
    connect(m_controller.get(),
            &DiagnosticController::suiteStateChanged,
            this,
            &DiagnosticBenchmarkPanel::onSuiteStateChanged);
    connect(m_controller.get(),
            &DiagnosticController::suiteStepRefused,
            this,
            &DiagnosticBenchmarkPanel::onSuiteStepRefused);
    connect(m_controller.get(),
            &DiagnosticController::suiteProgress,
            this,
            &DiagnosticBenchmarkPanel::onSuiteProgress);
    connect(m_controller.get(),
            &DiagnosticController::suiteComplete,
            this,
            &DiagnosticBenchmarkPanel::onSuiteComplete);
}

void DiagnosticBenchmarkPanel::connectStatusSignals() {
    connect(m_controller.get(),
            &DiagnosticController::operationProgress,
            this,
            &DiagnosticBenchmarkPanel::onOperationProgress);
    connect(m_controller.get(),
            &DiagnosticController::errorOccurred,
            this,
            &DiagnosticBenchmarkPanel::onErrorOccurred);
    connect(m_controller.get(),
            &DiagnosticController::driveWarning,
            this,
            &DiagnosticBenchmarkPanel::onDriveWarning);
    // Queued: the refusal comes while the Run click is still being handled, and its question
    // waits until that click has put the panel back as it was (nothing is running).
    connect(m_controller.get(),
            &DiagnosticController::diskTestRefused,
            this,
            &DiagnosticBenchmarkPanel::onDiskTestRefused,
            Qt::QueuedConnection);
    connect(m_controller.get(),
            &DiagnosticController::reportsGenerated,
            this,
            &DiagnosticBenchmarkPanel::onReportsGenerated);
}

// ============================================================================
// Helpers
// ============================================================================

void DiagnosticBenchmarkPanel::refreshPrimaryControls() {
    Q_ASSERT(m_hw_rescan_button);
    Q_ASSERT(m_smart_rescan_button);
    // A standalone diagnostic, the full suite, a stress test, or a quick action each
    // locks every operation-starting control. Computing from all the flags at once
    // keeps them from disagreeing -- even a stray completion that toggles one flag
    // mid-run cannot re-enable a control while another operation is still in flight.
    const bool idle = !m_operation_running && !m_suite_running && !m_stress_test_running &&
                      !m_qa_running;
    m_hw_rescan_button->setEnabled(idle);
    m_smart_rescan_button->setEnabled(idle);
    m_cpu_benchmark_button->setEnabled(idle);
    m_disk_benchmark_button->setEnabled(idle);
    m_mem_benchmark_button->setEnabled(idle);
    m_stress_start_button->setEnabled(idle);
    m_suite_run_button->setEnabled(idle);
    m_report_html_button->setEnabled(idle);
    m_report_json_button->setEnabled(idle);
    m_report_csv_button->setEnabled(idle);
    for (auto* qa_btn : m_qa_buttons) {
        qa_btn->setEnabled(idle);
    }
}

void DiagnosticBenchmarkPanel::setOperationRunning(bool running, bool ran_to_end) {
    m_operation_running = running;
    refreshPrimaryControls();

    if (running) {
        Q_EMIT statusMessage("Running...", 0);
        Q_EMIT progressUpdate(0, kProgressMaximum);
    } else if (ran_to_end) {
        Q_EMIT statusMessage("Ready", sak::kTimerStatusMessageMs);
        Q_EMIT progressUpdate(kProgressMaximum, kProgressMaximum);
    } else {
        // Stopped or failed before its end: the bar goes at once, as when idle; ended at its
        // maximum it read 100% (fix batch 5, F).
        Q_EMIT progressReset();
        Q_EMIT statusMessage("Ready", sak::kTimerStatusMessageMs);
    }
}

void DiagnosticBenchmarkPanel::logMessage(const QString& message) {
    Q_ASSERT(!message.isEmpty());
    Q_EMIT logOutput(message);
}

QString DiagnosticBenchmarkPanel::formatBytes(uint64_t bytes) {
    return sak::formatBytes(bytes);
}

QString DiagnosticBenchmarkPanel::formatUptime(uint64_t seconds) {
    if (seconds == 0) {
        return {"Unknown"};  // the boot time could not be read
    }
    const uint64_t days = seconds / 86'400;
    const uint64_t hours = (seconds % 86'400) / 3600;
    const uint64_t minutes = (seconds % 3600) / 60;

    if (days > 0) {
        return QString("%1 day%2, %3 hour%4")
            .arg(days)
            .arg(days != 1 ? "s" : "")
            .arg(hours)
            .arg(hours != 1 ? "s" : "");
    }
    if (hours > 0) {
        return QString("%1 hour%2, %3 min").arg(hours).arg(hours != 1 ? "s" : "").arg(minutes);
    }
    return QString("%1 min").arg(minutes);
}

// ============================================================================
// Quick Actions -- System Maintenance Section
// ============================================================================

QGroupBox* DiagnosticBenchmarkPanel::createSystemMaintenanceSection() {
    auto* group = new QGroupBox(tr("System Maintenance"), this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone,
        sak::ui::kMarginNone);  // the theme pads a group box (UI standard s2)
    layout->setSpacing(sak::ui::kSpacingDefault);

    auto* desc = new QLabel(tr("One-click system verification and optimization tools"), group);
    desc->setStyleSheet(
        sak::ui::textColorAndFontSizeStyle(sak::ui::kColorTextSecondary, sak::ui::kFontSizeBody));
    desc->setWordWrap(true);
    layout->addWidget(desc);

    auto* btn_layout = new QHBoxLayout();
    btn_layout->setSpacing(sak::ui::kSpacingDefault);

    const auto make_button = [&](const QString& text, const QString& tooltip, const QString& key) {
        auto* btn = new QPushButton(text, group);
        btn->setMinimumHeight(sak::ui::kUiButtonHeightDialog);
        btn->setMaximumHeight(sak::ui::kUiButtonHeightDialog);
        btn->setToolTip(tooltip);
        btn->setAccessibleName(text);
        btn->setStyleSheet(sak::ui::kCompactPrimaryButtonStyle);
        m_qa_buttons.insert(key, btn);
        btn_layout->addWidget(btn);
    };

    make_button(tr("Optimize Power"),
                tr("Apply high-performance power settings"),
                QStringLiteral("Optimize Power Settings"));
    make_button(tr("Verify System Files"),
                tr("Run SFC scan to verify system integrity (requires admin)"),
                QStringLiteral("Verify System Files"));
    make_button(tr("Check Disk Errors"),
                tr("Scan disk for filesystem errors (requires admin)"),
                QStringLiteral("Check Disk Errors"));
    make_button(tr("System Inventory Report"),
                tr("Collect a live inventory of this PC (Windows and license status, hardware, "
                   "storage, network) into a text file in a folder you choose"),
                QStringLiteral("System Inventory Report"));


    btn_layout->addStretch();
    layout->addLayout(btn_layout);

    m_qa_progress_bar = new QProgressBar(group);
    m_qa_progress_bar->setRange(0, kProgressMaximum);
    m_qa_progress_bar->setValue(0);
    m_qa_progress_bar->setVisible(false);
    layout->addWidget(m_qa_progress_bar);

    return group;
}

void DiagnosticBenchmarkPanel::createQuickActions() {
    // No default output folder: the inventory report asks where to save on every run (it wrote
    // to a fixed C:/SAK_Backups without saying so).
    const QString owner = QString::fromLatin1(kQuickActionOwner);
    RunningOperations::add(
        this,
        tr("Quick action"),
        [this, owner] { return m_quick_actions.hasRunsOf(owner); },
        [this, owner] { m_quick_actions.cancelRunsOf(owner); });

    connectRunsOf(m_quick_actions,
                  owner,
                  this,
                  {
                      .queued =
                          [this](const QuickActionRun& run, const QString& running_action) {
                              const QString text = quickActionQueuedText(run, running_action);
                              logMessage(text);
                              Q_EMIT statusMessage(text, sak::kTimerStatusDefaultMs);
                          },
                      .started = {},
                      .progress =
                          [this](const QuickActionRun&, const QString& message, int percent) {
                              Q_EMIT statusMessage(message, sak::kTimerStatusMessageMs);
                              m_qa_progress_bar->setValue(percent);
                          },
                      .log = [this](const QuickActionRun&,
                                    const QString& line) { logMessage(line); },
                      .finished =
                          [this](const QuickActionRun& run,
                                 const QuickAction::ExecutionResult& result,
                                 QuickAction::ActionStatus status) {
                              onQuickActionFinished(run, result, status);
                          },
                  });

    for (auto it = m_qa_buttons.constBegin(); it != m_qa_buttons.constEnd(); ++it) {
        const QString action_name = it.key();
        if (m_quick_actions.getAction(action_name) != nullptr) {
            connect(
                it.value(),
                &QPushButton::clicked,
                this,
                [this, action_name] { onQuickActionClicked(action_name); },
                Qt::QueuedConnection);
        }
    }
}

bool DiagnosticBenchmarkPanel::chooseQuickActionOutputFolder(const QString& action_name,
                                                             QString* folder) {
    if (action_name != QLatin1String(kInventoryReportName)) {
        return true;  // the other maintenance actions write no files
    }
    *folder = QFileDialog::getExistingDirectory(
        this,
        tr("Choose where to save the system inventory report"),
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation),
        QFileDialog::ShowDirsOnly);
    if (folder->isEmpty()) {
        // Said where it is seen too: in the log alone, the capture VM's run looked like one that
        // never finished, at "Ready" with no progress and no message (review 3).
        const QString cancelled = tr("System Inventory Report canceled: no folder was chosen");
        logMessage(cancelled);
        Q_EMIT statusMessage(cancelled, sak::kTimerStatusMessageMs);
        return false;
    }
    return true;
}

void DiagnosticBenchmarkPanel::onQuickActionClicked(const QString& action_name) {
    // Some quick actions shown in a diagnostic panel actually perform system REPAIRS
    // (SFC /scannow, DISM /RestoreHealth) that modify Windows system files. Those must
    // be confirmed rather than firing from a single click as if they were a read-only
    // scan (the controller has no confirmation channel of its own).
    if (action_name == QLatin1String(quick_action_elevation::kVerifySystemFilesName)) {
        const auto confirm = sak::showQuestionLogged(
            this,
            action_name,
            tr("\"%1\" runs system repair operations (SFC /scannow and, if corruption is "
               "found, DISM /RestoreHealth) that modify Windows system files. Run it now?")
                .arg(action_name),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (confirm != QMessageBox::Yes) {
            return;
        }
    }
    QString folder;
    if (!chooseQuickActionOutputFolder(action_name, &folder)) {
        return;
    }
    logMessage(QString("Executing: %1").arg(action_name));
    Q_EMIT statusMessage(QString("Running: %1...").arg(action_name), sak::kTimerStatusMessageMs);
    m_qa_progress_bar->setValue(0);
    m_qa_progress_bar->setVisible(true);
    m_qa_running = true;
    refreshPrimaryControls();  // lock out overlapping diagnostic/suite/stress work
    // The folder travels with this run: one queued behind another caller's still writes here.
    m_quick_actions.requestRun({
        .action_name = action_name,
        .owner = QString::fromLatin1(kQuickActionOwner),
        .output_folder = folder,
    });
}

void DiagnosticBenchmarkPanel::onQuickActionFinished(const QuickActionRun& run,
                                                     const QuickAction::ExecutionResult& result,
                                                     QuickAction::ActionStatus status) {
    // This run is over; the controls stay locked while another run of this panel is queued.
    m_qa_running = m_quick_actions.hasRunsOf(QString::fromLatin1(kQuickActionOwner));
    refreshPrimaryControls();
    if (!m_qa_running) {
        m_qa_progress_bar->setVisible(false);
    }
    const QString text = quickActionOutcomeText(run, result, status);
    logMessage(text);
    Q_EMIT statusMessage(text, sak::kTimerStatusDefaultMs);
    if (status == QuickAction::ActionStatus::Failed && !result.inconclusive) {
        sak::logError("Diagnostics quick action failed: {} - {}",
                      run.action_name.toStdString(),
                      result.message.toStdString());
    }
}

}  // namespace sak
