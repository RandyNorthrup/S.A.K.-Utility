// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file main_window.cpp
/// @brief Implements the main application window with tabbed panel navigation

#include "sak/main_window.h"

#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
#include "sak/ai_assistant_panel.h"
#endif
#include "sak/advanced_search_panel.h"
#include "sak/advanced_uninstall_panel.h"
#include "sak/app_action_service.h"
#include "sak/app_installation_panel.h"
#include "sak/config_manager.h"
#include "sak/detachable_log_window.h"
#include "sak/diagnostic_benchmark_panel.h"
#include "sak/elevation_gate.h"
#include "sak/elevation_manager.h"
#include "sak/eliding_status_bar.h"
#include "sak/email_inspector_panel.h"
#include "sak/image_flasher_panel.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/message_box_helpers.h"
#include "sak/network_diagnostic_panel.h"
#include "sak/organizer_panel.h"
#include "sak/ost_converter_widget.h"
#include "sak/panel_chrome.h"
#include "sak/partition_manager_panel.h"
#include "sak/process_runner.h"
#include "sak/quick_action_controller.h"
#include "sak/rich_text_safety.h"
#include "sak/running_work_exit_guard.h"
#include "sak/screen_fit.h"
#include "sak/style_constants.h"
#include "sak/user_migration_panel.h"
#include "sak/version.h"
#include "sak/vulnerability_panel.h"
#include "sak/web_host_runtime.h"
#include "sak/whole_tabs_tab_bar.h"
#include "sak/widget_helpers.h"
#include "sak/wifi_manager_panel.h"
#include "sak/windows11_theme.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QBoxLayout>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMoveEvent>
#include <QPixmap>
#include <QResizeEvent>
#include <QRhiWidget>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSize>
#include <QSizePolicy>
#include <QSysInfo>
#include <QTabBar>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <tuple>
#include <utility>

#include <windows.h>

namespace sak {

namespace {

constexpr int kStatusIconSize = ui::kUiIconSmall;
constexpr int kDefaultPanelStatusTimeoutMs = kTimerStatusDefaultMs;
constexpr int kDirectTabShortcutCount = 9;
// Per-tab cap on the retained log backing store. Untrusted file/network/AI output flows
// into these lines, so the store is bounded and evicts the oldest rather than growing for
// the whole session.
constexpr int kMaxPanelLogLines = 5000;
constexpr int kTenthTabIndex = 9;
constexpr int kTabShortcutBaseOffset = 10;
constexpr int kShiftTabShortcutCount = 5;
constexpr auto kTabScrollButtonObjectName = "sakTabScrollButton";
constexpr auto kTabScrollDirectionProperty = "sakTabScrollDirection";
constexpr auto kTabScrollDirectionLeft = "left";
constexpr auto kTabScrollDirectionRight = "right";

constexpr char kAboutTabHtml[] = R"SAKABOUT(
<h2>Swiss Army Knife (S.A.K.) Utility</h2>
<div class="subtitle">A portable Windows toolkit for PC technicians, IT pros, and sysadmins.<br/>
Built with modern C++23 and Qt 6 for Windows 10/11 x64.</div>

<div class="section">
    <div class="section-title">AI Assistant</div>
    <ul>
        <li><b>Chat</b> - Talk to the AI provider you choose about this PC. The AI can run S.A.K.'s own tools, PowerShell and command lines, and every change waits for your approval in Assisted mode</li>
        <li><b>Providers</b> - OpenAI, Anthropic, Google Gemini, Meta, Mistral, xAI, DeepSeek, Groq, Z.ai and OpenRouter with your own account, a ChatGPT plan, or a model on your own network through Ollama, LM Studio or llama.cpp</li>
        <li><b>Access Modes</b> - Chat and Research, Assisted, and Unattended set what the AI may do on this PC and what it asks about first</li>
        <li><b>Workflows</b> - Built-in diagnostic, repair, cleanup, network, software and reporting workflows, run step by step or all at once. Duplicate one and edit it, or make, import and export your own</li>
        <li><b>Attachments &amp; Instructions</b> - Give a chat pictures, documents and standing instructions</li>
        <li><b>Browser Control</b> - Let the AI work in your browser while you watch, off until you turn it on</li>
        <li><b>Service Reports</b> - A report of a chat: what was found, what was done and what is left to do</li>
    </ul>
</div>

<div class="section">
    <div class="section-title">Migration &amp; Backup</div>
    <ul>
        <li><b>User Profile Backup &amp; Restore</b> - Step-by-step wizards with smart filtering, per-user customization, AES-256 encryption, and NTFS permission handling. The backup records which installed applications have a known Chocolatey package, and the restore offers to reinstall them</li>
        <li><b>Quick Tools</b> - One-click Screenshot Settings capture and BitLocker Key Backup integrated directly into the panel</li>
    </ul>
</div>

<div class="section">
    <div class="section-title">Diagnostics &amp; Benchmarking</div>
    <ul>
        <li><b>Hardware Inventory</b> - CPU, memory, storage, GPU, and OS details</li>
        <li><b>SMART Disk Health</b> - Drive health, temperature, power-on hours, and attribute monitoring via bundled smartmontools</li>
        <li><b>Benchmarks</b> - CPU (single/multi-thread), disk (sequential &amp; random I/O), memory (bandwidth &amp; latency)</li>
        <li><b>Stress Testing</b> - CPU, memory, and disk stress with real-time thermal monitoring and configurable auto-abort</li>
        <li><b>System Maintenance</b> - Optimize Power Settings, Verify System Files, Check Disk Errors, and System Inventory Report</li>
        <li><b>Report Export</b> - HTML, JSON, and CSV reports</li>
    </ul>
</div>

<div class="section">
    <div class="section-title">Partition Manager</div>
    <ul>
        <li><b>Disk Workspace</b> - Disk map, partition table, right-click actions, a queue of pending changes, dry run, and a before and after review when you apply them</li>
        <li><b>Queued Operations</b> - Create, delete, format, resize, move start, merge, split, clone, image, restore, label, drive-letter, type ID, active flag, hide/unhide, wipe, initialize, delete-all, and boot repair flows</li>
        <li><b>More Tools</b> - Quick Partition, Extend Partition, Allocate Free Space, Allocate Free Space To, Space Analyzer, Disk Benchmark, BitLocker status, Disk Defrag, SSD erase (TRIM + overwrite), Data Recovery, OS migration, and Make Bootable Media</li>
        <li><b>Safety</b> - Backup to another volume, typed confirmations, guards on system, boot and removable disks, a preview of each script, and checks of what was written</li>
        <li><b>Testing</b> - On the v0.10.0 code, Partition Manager operations, including boot repair, MBR-to-GPT conversion and OS migration, ran through the app on disposable virtual machines and virtual disks. Some operations were also tested on one SAMSUNG MZVL2512HCJQ-00BH1 512 GB NVMe SSD and one Seagate Expansion Desk 8 TB USB disk. Internal SATA drives were not tested, and results on other devices may differ. SSD erase is TRIM plus overwrite, not an ATA or NVMe sanitize. Separately, on earlier code (June to August 2026), S.A.K.'s HFS+ and APFS write engine was validated with Apple's own tools. Back up before changing a disk.</li>
    </ul>
</div>

<div class="section">
    <div class="section-title">File Management</div>
    <ul>
        <li><b>File Organizer</b> - Organize files by type with preview mode, customizable categories, and collision handling</li>
        <li><b>Duplicate Finder</b> - Content-based hash detection with parallel hashing and configurable minimum-size filtering</li>
        <li><b>File Explorer</b> - Tabs, two panes, tags and previews for this PC's drives, and for Linux and Mac disks and disk images that Windows cannot open</li>
        <li><b>Advanced Search</b> - Search inside files with regular expressions, and in binary data, archives, picture details and file properties</li>
    </ul>
</div>

<div class="section">
    <div class="section-title">Application Management</div>
    <ul>
        <li><b>App Installation</b> - Search Chocolatey packages, build an install queue from presets or saved lists, bulk-install on a new PC, and offline deployment with direct installer downloads</li>
        <li><b>Advanced Uninstall</b> - Deep application removal with leftover scanning, registry snapshot diffs, and recycle bin support</li>
        <li><b>Vulnerability Scanner</b> - Check installed apps against CISA KEV, or look up one package in CISA KEV, NVD, GitHub Security Advisories, and OSV, with patch guidance and CSV/JSON export</li>
    </ul>
</div>

<div class="section">
    <div class="section-title">Imaging</div>
    <ul>
        <li><b>Image Flasher</b> - Flash ISOs/IMGs to USB with streaming decompression and system-drive protection</li>
        <li><b>Windows ISO Download</b> - Build Windows ISOs from Microsoft UUP payloads through the UUP Dump API and bundled UUP-to-ISO tooling</li>
        <li><b>Linux &amp; Boot Tools</b> - Download library of verified boot images: Linux desktops and servers, rescue and disk tools, memory tests, Proxmox, TrueNAS, OPNsense and more, each checked against its vendor's checksum and signature</li>
    </ul>
</div>

<div class="section">
    <div class="section-title">Network Management</div>
    <ul>
        <li><b>Network Diagnostics</b> - Ping, traceroute, MTR, DNS lookup, port scan, bandwidth test, Wi-Fi analyzer, active connections, firewall auditor, network share browser, and HTML or JSON reports</li>
        <li><b>Network Adapters</b> - Adapter inspector with configuration backup and restore across machines, plus one-click Reset Network Settings</li>
        <li><b>Wi-Fi Manager</b> - QR code generation, network scanning, bulk export, and connection scripts</li>
    </ul>
</div>

<div class="section">
    <div class="section-title">Email &amp; Data Forensics</div>
    <ul>
        <li><b>PST/OST/MBOX Email Tools</b> - Offline forensic inspection of Outlook and Thunderbird email archives without client installation</li>
        <li><b>Email Search &amp; Export</b> - Full-text search across thousands of items with checkbox export to HTML, TXT, EML, PDF, ICS, VCF, and CSV formats</li>
        <li><b>Contacts Browser</b> - Searchable address book with sortable columns and export to VCF or CSV</li>
        <li><b>Calendar Viewer</b> - Month, week, and day views with event details and export to ICS or CSV</li>
        <li><b>Attachments Browser</b> - Scan all emails for attachments with type filtering, search, and batch extraction</li>
        <li><b>Email Profile Manager</b> - Backup and restore profiles for Outlook, Thunderbird, and Windows Mail</li>
        <li><b>Orphaned File Discovery</b> - Scan drives for orphaned PST, OST, and MBOX files not linked to active profiles</li>
        <li><b>OST/PST Converter</b> - Multi-threaded bulk conversion to MBOX with deleted item recovery</li>
    </ul>
</div>

<div class="footer">
    Portable ZIP - no installer required. AI chats and keys stay in the app's own folder.<br/>
    <a href="https://github.com/RandyNorthrup/S.A.K.-Utility">GitHub</a> &middot; AGPL-3.0 license
</div>
)SAKABOUT";

constexpr char kLicenseTabHtml[] = R"SAKLICENSE(
<h3>GNU Affero General Public License v3.0</h3>
<p>Copyright &copy; 2025-2027 Randy Northrup</p>
<p>This program is free software: you can redistribute it and/or modify
it under the terms of the GNU Affero General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.</p>
<p>This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
GNU Affero General Public License for more details.</p>
<p>You should have received a copy of the GNU Affero General Public License
along with this program. If not, see
<a href="https://www.gnu.org/licenses/">https://www.gnu.org/licenses/</a>.</p>
<p><b>Note:</b> This application uses Qt Framework (LGPL v3), Chocolatey (Apache 2.0),
smartmontools (GPLv2), aria2 (GPLv2), UUPMediaCreator (MIT), iPerf3 (BSD 3-Clause),
qrcodegen (MIT), and additional open-source libraries. See the Credits tab
for the full list.</p>
)SAKLICENSE";

constexpr char kCreditsTabHtml[] = R"SAKCREDITS(
<h3>Development</h3>
<p><b>Lead Developer:</b> Randy Northrup</p>

<h3>Third-Party Components</h3>

<div class="dep">
    <b><a href="https://www.qt.io/">Qt 6.11</a></b> - LGPL v3<br/>
    <span class="desc">The application's windows, threads, networking and resources</span>
</div>
<div class="dep">
    <b><a href="https://www.chromium.org/">Qt WebEngine (Chromium)</a></b> - LGPL v3, BSD 3-Clause and others<br/>
    <span class="desc">The AI chat, the workflow canvas and the email preview. Chromium's own notices are in CHROMIUM_NOTICES.txt</span>
</div>
<div class="dep">
    <b>Chat UI bundle components</b> - MIT, ISC and BSD 3-Clause<br/>
    <span class="desc">The 74 packages compiled into the AI chat's page, each named in THIRD_PARTY_LICENSES.md</span>
</div>
<div class="dep">
    <b><a href="https://models.dev/">models.dev catalog</a></b> - MIT<br/>
    <span class="desc">AI model prices and limits</span>
</div>
<div class="dep">
    <b><a href="https://www.kernel.org/pub/linux/kernel/people/tytso/e2fsprogs/">Partition filesystem tools</a></b> - GPLv2, APSL 2.0 and GPLv3<br/>
    <span class="desc">e2fsprogs and hfsprogs: format, check and repair of ext2/3/4 and HFS+</span>
</div>
<div class="dep">
    <b><a href="https://opensource.apple.com/apsl/">Apple HFS+ case-folding table</a></b> - APSL 2.0<br/>
    <span class="desc">File name order on HFS+ volumes</span>
</div>
<div class="dep">
    <b><a href="https://github.com/lzfse/lzfse">lzfse / lzvn</a></b> - BSD 3-Clause (Apple)<br/>
    <span class="desc">Compressed files on Mac volumes</span>
</div>
<div class="dep">
    <b><a href="https://www.smartmontools.org/">smartmontools</a></b> - GPLv2<br/>
    <span class="desc">SMART disk health (bundled smartctl)</span>
</div>
<div class="dep">
    <b><a href="https://github.com/OSTooling/UUPMediaCreator">UUPMediaCreator</a></b> - MIT (OSTooling)<br/>
    <span class="desc">Windows update files to ISO (patched build, AppX provisioning skipped)</span>
</div>
<div class="dep">
    <b><a href="https://wimlib.net/">wimlib / libwim</a></b> - LGPL v2.1+ (Eric Biggers)<br/>
    <span class="desc">Windows image files (bundled with UUPMediaCreator)</span>
</div>
<div class="dep">
    <b><a href="https://aria2.github.io/">aria2</a></b> - GPLv2<br/>
    <span class="desc">Downloads of Windows and Linux images</span>
</div>
<div class="dep">
    <b><a href="https://monocypher.org/">Monocypher</a></b> - CC0 1.0 or BSD 2-Clause<br/>
    <span class="desc">Signature checks of downloaded boot images</span>
</div>
<div class="dep">
    <b><a href="https://chocolatey.org/">Chocolatey</a></b> - Apache 2.0<br/>
    <span class="desc">Package manager for app installation and migration</span>
</div>
<div class="dep">
    <b><a href="https://www.7-zip.org/">7-Zip</a></b> - LGPL v2.1+ and the unRAR restriction<br/>
    <span class="desc">Archives in Chocolatey packages</span>
</div>
<div class="dep">
    <b><a href="https://github.com/RandyNorthrup/WinAppMigrator">WinAppMigrator</a></b> - MIT<br/>
    <span class="desc">Advanced Uninstall's install records and shared items</span>
</div>
<div class="dep">
    <b><a href="https://iperf.fr/">iPerf3</a></b> - BSD 3-Clause<br/>
    <span class="desc">LAN bandwidth testing (bundled iperf3.exe)</span>
</div>
<div class="dep">
    <b><a href="https://www.nayuki.io/page/qr-code-generator-library">qrcodegen</a></b> - MIT (Project Nayuki)<br/>
    <span class="desc">QR codes</span>
</div>
<div class="dep">
    <b><a href="https://www.zlib.net/">zlib</a></b> - zlib License<br/>
    <span class="desc">gzip compression</span>
</div>
<div class="dep">
    <b><a href="https://sourceware.org/bzip2/">bzip2</a></b> - BSD-style<br/>
    <span class="desc">bzip2 compression</span>
</div>
<div class="dep">
    <b><a href="https://tukaani.org/xz/">XZ Utils (liblzma)</a></b> - 0BSD / Public Domain<br/>
    <span class="desc">LZMA compression</span>
</div>
<div class="dep">
    <b><a href="https://icons8.com/">Icons8</a></b> - Icons8 Free License<br/>
    <span class="desc">Windows 11 Filled (Fluent) SVG icons with attribution</span>
</div>
<div class="dep">
    <b><a href="https://github.com/files-community/Files">Files Community Icons</a></b> - MIT<br/>
    <span class="desc">File Explorer's icons</span>
</div>
<div class="dep">
    <b>Microsoft Visual C++ runtime</b> - Microsoft Software License Terms<br/>
    <span class="desc">The C and C++ standard library</span>
</div>
<div class="dep">
    <b>Windows cryptography (BCrypt)</b> - OS component<br/>
    <span class="desc">AES-256 encryption, PBKDF2 and SHA-256</span>
</div>

<h3>Special Thanks</h3>
<p>To the C++ and Qt communities for their excellent documentation and support.</p>
<p>To Microsoft for Windows API documentation, PowerShell, Windows SDK, and ADK tools.</p>
)SAKCREDITS";

// Tab tooltips carry no hardcoded shortcut hints: the Ctrl+N hint depends on
// the tab's actual index (which shifts with SAK_ENABLE_AI_ASSISTANT), so it
// is appended per-index by UpdateTabShortcutHints below.
constexpr char kTooltipUserMigration[] = "Backup and restore user profiles";
constexpr char kTooltipOrganizer[] = "Organize files, find duplicates, and advanced search";
constexpr char kTooltipAppManagement[] = "Install, uninstall, and manage applications";
constexpr char kTooltipImageFlasher[] = "Flash ISO images to USB drives";
constexpr char kTooltipDiagnostics[] = "System diagnostics, benchmarks, and stress tests";
constexpr char kTooltipNetworkManagement[] =
    "Network diagnostics, Wi-Fi management, and connectivity tools";
constexpr char kTooltipEmailTool[] =
    "Inspect PST, OST, and MBOX email files - search, export, and manage profiles";

#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
constexpr char kTooltipAiAssistant[] =
    "AI-assisted research, reports, and full-access PC repair workflows";
#endif

constexpr int kTabIconSize = 20;
/// The resource path of a tab's icon, kept on the tab's page.
constexpr char kTabIconPathProperty[] = "sakTabIconPath";

bool isAccessibilityAuditMode() {
    const auto* app = QCoreApplication::instance();
    return (app != nullptr) && app->property("sakAccessibilityAudit").toBool();
}

bool isStartupSmokeMode() {
    const auto* app = QCoreApplication::instance();
    return (app != nullptr) && app->property("sakStartupSmokeTest").toBool();
}

bool isHeadlessStartupSmokeMode() {
    const auto* app = QCoreApplication::instance();
    return (app != nullptr) && app->property("sakStartupSmokeHeadless").toBool();
}

void logLazyTabTransition(int slot, const char* step, QElapsedTimer* timer) {
    const auto elapsed_ms = timer->restart();
    if (!isStartupSmokeMode()) {
        return;
    }
    logDebug("MainWindow startup: lazy slot {} {} took {} ms", slot, step, elapsed_ms);
    logger::instance().flush();
}

void addTabWithTooltip(QTabWidget* tab_widget,
                       QWidget* panel,
                       const char* tab_title,
                       const char* tooltip,
                       const char* icon_path = nullptr) {
    Q_ASSERT(tab_widget);
    Q_ASSERT(panel);
    Q_ASSERT(tab_title);
    Q_ASSERT(tooltip);

    const QIcon icon =
        (icon_path != nullptr) ? sak::tabIcon(QString::fromUtf8(icon_path), kTabIconSize) : QIcon();
    const int idx = icon.isNull() ? tab_widget->addTab(panel, QString::fromUtf8(tab_title))
                                  : tab_widget->addTab(panel, icon, QString::fromUtf8(tab_title));
    if (!icon.isNull()) {
        tab_widget->setIconSize(QSize(kTabIconSize, kTabIconSize));
        // Drawn again in the other theme's drawing when the theme changes (refreshTabIcons).
        panel->setProperty(kTabIconPathProperty, QString::fromUtf8(icon_path));
    }
    tab_widget->setTabToolTip(idx, QString::fromUtf8(tooltip));
    // Base tooltip without the shortcut hint; UpdateTabShortcutHints rebuilds
    // the visible tooltip from this whenever tab positions are final.
    tab_widget->tabBar()->setTabData(idx, QString::fromUtf8(tooltip));

    // Every tool page paints the theme's page color behind its content. A panel class of its own
    // paints no style-sheet background unless asked, so the Image Flasher's, Partition Manager's
    // and File Management's step and Log rows took the window's #eef2f7 (dark #111827) while every
    // other Log row sat on the page color (review 5, Z15).
    panel->setAttribute(Qt::WA_StyledBackground, true);

    // Set accessible name on the panel widget so screen readers
    // identify each tab's content area
    const QString title = QString::fromUtf8(tab_title);
    panel->setAccessibleName(title + QStringLiteral(" panel"));
    panel->setAccessibleDescription(QString::fromUtf8(tooltip));

    // Also set accessible text on the tab bar tab via tab widget
    tab_widget->setTabWhatsThis(idx, QString::fromUtf8(tooltip));
}

/// Shortcut hint for a tab index, mirroring createKeyboardShortcuts exactly:
/// Ctrl+1..9 select indices 0..8, Ctrl+0 selects index 9, and Ctrl+Shift+1..5
/// select indices 10..14.
QString tabShortcutHint(int index) {
    if (index < kDirectTabShortcutCount) {
        return QStringLiteral(" (Ctrl+%1)").arg(index + 1);
    }
    if (index == kTenthTabIndex) {
        return QStringLiteral(" (Ctrl+0)");
    }
    // The two branches above have already returned for every index below
    // kTabShortcutBaseOffset, negative ones included, so only the upper bound is left to
    // test. The assert fails the build if the constants ever stop lining up that way.
    static_assert(kDirectTabShortcutCount == kTenthTabIndex &&
                      kTenthTabIndex + 1 == kTabShortcutBaseOffset,
                  "tab shortcut ranges drifted; tabShortcutHint lost its lower bound");
    if (index < kTabShortcutBaseOffset + kShiftTabShortcutCount) {
        return QStringLiteral(" (Ctrl+Shift+%1)").arg(index - kTabShortcutBaseOffset + 1);
    }
    return {};
}

/// Rebuild every tab's tooltip as its stored base text plus the shortcut hint
/// for the index the tab actually occupies, so the advertised Ctrl+N always
/// selects the tab it is written on regardless of build configuration.
void updateTabShortcutHints(QTabWidget* tab_widget) {
    Q_ASSERT(tab_widget);
    const QTabBar* bar = tab_widget->tabBar();
    for (int idx = 0; idx < tab_widget->count(); ++idx) {
        const QString base = bar->tabData(idx).toString();
        if (base.isEmpty()) {
            continue;
        }
        const QString tooltip = base + tabShortcutHint(idx);
        tab_widget->setTabToolTip(idx, tooltip);
        tab_widget->setTabWhatsThis(idx, tooltip);
        if (QWidget* panel = tab_widget->widget(idx)) {
            panel->setAccessibleDescription(tooltip);
        }
    }
}

void applyHtmlBrowserTheme(QTextBrowser* browser) {
    if (browser == nullptr) {
        return;
    }
    browser->setStyleSheet(ui::tabPageTextStyle());
    browser->document()->setDefaultStyleSheet(ui::htmlBrowserDocumentStyleSheet());
    browser->document()->setDocumentMargin(ui::kMarginMedium);
    const QString html = browser->property("sakHtmlContent").toString();
    if (!html.isEmpty()) {
        browser->setHtml(html);
    }
}

void applyThemedHtmlBrowsers(QWidget* root) {
    if (root == nullptr) {
        return;
    }
    const auto browsers = root->findChildren<QTextBrowser*>();
    for (QTextBrowser* browser : browsers) {
        if ((browser != nullptr) && browser->property("sakThemedHtmlBrowser").toBool()) {
            applyHtmlBrowserTheme(browser);
        }
    }
}

QTextBrowser* createHtmlBrowser(QWidget* parent, const char* html, const QString& accessible_name) {
    Q_ASSERT(parent);
    Q_ASSERT(html);
    Q_ASSERT(!accessible_name.isEmpty());

    auto* browser = new QTextBrowser(parent);
    // Its links open through openWebUrlInShell, which gives the browser the child working
    // directory (W-D9); Qt's own link handling would open them with QDesktopServices::openUrl.
    browser->setOpenExternalLinks(false);
    browser->setOpenLinks(false);
    // The page that opens first kept the frame's pixel its style sheet takes away from the others.
    browser->setFrameShape(QFrame::NoFrame);
    QObject::connect(browser, &QTextBrowser::anchorClicked, browser, [browser](const QUrl& url) {
        if (auto opened = sak::openWebUrlInShell(url); !opened) {
            sak::showOpenFailureLogged(browser, opened.error());
        }
    });
    browser->setAccessibleName(accessible_name);
    browser->setProperty("sakThemedHtmlBrowser", true);
    browser->setProperty("sakHtmlContent", QString::fromUtf8(html));
    applyHtmlBrowserTheme(browser);
    return browser;
}

/// An About page: its text inside a margin that is the page's own. As padding of the browser the
/// margin was missing on the page that opens first, whose text stood 8 px further left than that of
/// the others (screen check, 2027-01-01).
QWidget* createHtmlPage(QWidget* parent, const char* html, const QString& accessible_name) {
    auto* page = new QWidget(parent);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(
        ui::kMarginSmall, ui::kMarginSmall, ui::kMarginSmall, ui::kMarginSmall);
    layout->addWidget(createHtmlBrowser(page, html, accessible_name));
    return page;
}

bool sequenceLiveOnWidget(const QWidget* owner,
                          const QWidget* focus,
                          const QKeySequence& sequence) {
    const auto shortcuts = owner->findChildren<QShortcut*>(Qt::FindDirectChildrenOnly);
    for (const QShortcut* shortcut : shortcuts) {
        const bool live = shortcut->context() == Qt::WidgetWithChildrenShortcut ||
                          (shortcut->context() == Qt::WidgetShortcut && owner == focus);
        if (live && shortcut->isEnabled() && shortcut->keys().contains(sequence)) {
            return true;
        }
    }
    const auto actions = owner->actions();
    for (const QAction* action : actions) {
        const bool live = action->shortcutContext() == Qt::WidgetWithChildrenShortcut ||
                          (action->shortcutContext() == Qt::WidgetShortcut && owner == focus);
        if (live && action->isEnabled() && action->shortcuts().contains(sequence)) {
            return true;
        }
    }
    return false;
}

/// True when @p focus or a widget between it and @p window binds @p sequence itself, with a
/// context that is live for that focus -- a panel's own shortcut, which then wins.
bool focusedPanelOwnsSequence(const QWidget* focus,
                              const QWidget* window,
                              const QKeySequence& sequence) {
    for (const QWidget* owner = focus; owner != nullptr && owner != window;
         owner = owner->parentWidget()) {
        if (sequenceLiveOnWidget(owner, focus, sequence)) {
            return true;
        }
    }
    return false;
}

QWidget* addEmptyPanelTab(QTabWidget* tabs, const QString& title) {
    auto* shell = new QWidget(tabs);
    auto* layout = new QVBoxLayout(shell);
    layout->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    layout->setSpacing(ui::kSpacingNone);
    tabs->addTab(shell, title);
    return shell;
}

}  // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent), m_quick_actions(createAppQuickActionController()) {
    QElapsedTimer startup_timer;
    startup_timer.start();
    setupUi();
    logDebug("MainWindow startup: setupUi took {} ms", startup_timer.restart());
    loadWindowState();
    logDebug("MainWindow startup: loadWindowState took {} ms", startup_timer.elapsed());
}

MainWindow::~MainWindow() {
    // Must be first: stops the tab-change status-bar handlers from running while
    // the window is being destroyed (they would dereference freed tool panels).
    m_shutting_down = true;
    // The panels' windows close as they are destroyed; this window no longer watches for them.
    qApp->removeEventFilter(this);
    // Child widgets are destroyed after this window's members; focus moving while they go must
    // not reach m_window_shortcuts.
    disconnect(m_focus_connection);
    saveWindowState();
#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
    // The assistant's background workers dereference the panel. release() destroys it once
    // they have stopped, or reports an overrun and keeps it alive until they do -- never a
    // destruction underneath a live worker.
    AiAssistantPanel::release(std::move(m_ai_assistant_panel));
#endif
}

/// Qt draws a window that holds a web page through Direct3D, and makes a window that did not start
/// that way anew when the page comes into it. The AI chat comes a few seconds after the start: the
/// whole window was gone for a quarter of a second then (measured 2027-01-01). A widget that draws
/// through Direct3D, here from the start and never shown, has the window start that way.
void MainWindow::startOnTheWebPagesSurface() {
    if (!WebHostRuntime::isPrepared()) {
        return;  // No web page can come, and no software rendering was chosen (W-D12).
    }
    auto* surface = new QRhiWidget(this);
    surface->setObjectName(QStringLiteral("webPagesSurface"));
    surface->hide();
}

void MainWindow::setupUi() {
    setWindowTitle("S.A.K. Utility - Swiss Army Knife Utility");
    m_exit_guard = new RunningWorkExitGuard(this);
    setMinimumSize(sak::kMainWindowMinW, sak::kMainWindowMinH);
    // On a laptop's screen (1366x768, or 1920x1080 at 150%) the first start's 800 px put the
    // footers and the status bar under the taskbar.
    resize(sak::kMainWindowInitW,
           std::min(sak::kMainWindowInitH, sak::ui::roomForWindowHeight(*this)));
    startOnTheWebPagesSurface();

    // Create central tab widget. When the tabs scroll, only whole tabs show, the open one among
    // them ("ager" of Partition Manager was cut at the arrow).
    m_tab_widget = new sak::WholeTabsTabWidget(this);
    m_tab_widget->setTabPosition(QTabWidget::North);
    m_tab_widget->setDocumentMode(true);
    // No line behind the tabs: document mode asks for one, and Windows 10's style drew it dark,
    // above the row.
    m_tab_widget->tabBar()->setDrawBase(false);
    m_tab_widget->setUsesScrollButtons(true);   // Scroll tabs when window is narrow
    m_tab_widget->setElideMode(Qt::ElideNone);  // Don't truncate tab labels

    m_tab_widget->setAccessibleName(tr("Main panel tabs"));
    m_tab_widget->setAccessibleDescription(
        tr("Tab bar for switching between application panels. "
           "Use Ctrl+1..9 for tabs 1-9, Ctrl+0 for tab 10, "
           "or Ctrl+Tab / Ctrl+Shift+Tab to cycle."));
    setCentralWidget(m_tab_widget);

    // Create UI elements. Phase timings are debug-level: a build that lowers the logger level
    // can attribute a slow launch to a phase, and the default log keeps the one info startup
    // line, main's "application ready in N ms".
    QElapsedTimer phase_timer;
    phase_timer.start();
    createStatusBar();
    logDebug("MainWindow startup: status bar took {} ms", phase_timer.restart());

    // Create shared log window BEFORE panels so connectLog() can reference it
    m_logWindow = new DetachableLogWindow(tr("S.A.K. Log"), this);
    logDebug("MainWindow startup: log window took {} ms", phase_timer.restart());

    createPanels();
    logDebug("MainWindow startup: panels took {} ms", phase_timer.restart());
    createKeyboardShortcuts();

    // Every mode, the accessibility audit included, wires the window the way a user gets it.
    // Apply chevron icons to the tab-bar scroll buttons.
    // Qt creates the scroll QToolButtons lazily when tabs overflow, so we
    // re-apply after layout and on tab changes to cover all cases.
    QTimer::singleShot(0, this, &MainWindow::applyTabBarChevrons);
    connect(m_tab_widget, &QTabWidget::currentChanged, this, [this](int) {
        QTimer::singleShot(0, this, &MainWindow::applyTabBarChevrons);
        updatePanelStatus();
#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
        updateAiStatusBarVisibility();
#endif
    });

    updateStatus("Ready", 0);
}

void MainWindow::createStatusBar() {
    QElapsedTimer status_timer;
    status_timer.start();
    if (isStartupSmokeMode()) {
        logDebug("MainWindow startup: entering status bar construction");
        logger::instance().flush();
    }

    // A timed message too long for the bar is shortened in its middle, the whole of it in the
    // tooltip: Reset Network's result lost the folder it named ("saved to C:\SA").
    setStatusBar(new sak::ElidingStatusBar(this));

    // Persistent status label. Every panel relays status text through it, and that text embeds
    // file paths, program names, adapter names and AI output, so it renders verbatim, shortened
    // in its middle like a timed message when it does not fit.
    m_status_label = new sak::ElidingLabel(this);
    m_status_label->setTextFormat(Qt::PlainText);
    m_status_label->setElideMode(Qt::ElideMiddle);
    m_status_label->setFullText(tr("Ready"));
    m_status_label->setContentsMargins(
        sak::ui::kMarginTight, sak::ui::kMarginNone, sak::ui::kMarginTight, sak::ui::kMarginNone);
    statusBar()->addWidget(m_status_label, 1);
    if (isStartupSmokeMode()) {
        logDebug("MainWindow startup: first status label ready after {} ms",
                 status_timer.elapsed());
        logger::instance().flush();
    }

    // The status, counts and color key of the panel or sub-tab on screen (sak::PanelChrome). Not
    // permanent, so a timed message covers it as it covers the label; it takes the label's place
    // while the panel has status and nothing else is being said.
    m_panel_status_strip = new sak::PanelStatusStrip(this);
    m_panel_status_strip->setVisible(false);
    statusBar()->addWidget(m_panel_status_strip, 1);
    connect(sak::PanelChromeHub::instance(),
            &sak::PanelChromeHub::activeChromeMayHaveChanged,
            this,
            &MainWindow::updatePanelStatus);

#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
    // Mirrors the AI panel's run details (model/tool text), so it renders verbatim too.
    // Squeezed by the status bar it ends in an ellipsis, with the whole text in its tooltip.
    m_ai_status_label = new sak::ElidingLabel(this);
    m_ai_status_label->setTextFormat(Qt::PlainText);
    m_ai_status_label->setContentsMargins(sak::ui::kSpacingDefault,
                                          sak::ui::kMarginNone,
                                          sak::ui::kSpacingDefault,
                                          sak::ui::kMarginNone);
    // Left-aligned: squeezed by the status bar, a right-aligned label cut the start of its text.
    m_ai_status_label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_ai_status_label->setStyleSheet(
        sak::ui::fontWeightAndColorStyle(ui::kFontWeightSemibold, sak::ui::kColorTextSecondary));
    m_ai_status_label->setVisible(false);
#endif

    // Progress bar (hidden by default, fixed size to prevent resizing)
    m_progress_bar = new QProgressBar(this);
    m_progress_bar->setFixedWidth(sak::kProgressBarMaxW);
    m_progress_bar->setFixedHeight(sak::kProgressBarMaxH);
    m_progress_bar->setTextVisible(true);
    m_progress_bar->setVisible(false);
    statusBar()->addPermanentWidget(m_progress_bar);

    // A timed message keeps its own time, which stands still while a modal window is open
    // (eventFilter): Offline Deploy's refusal started its 5 s with its box, and anyone who read
    // the box for longer came back to "Ready" (fix batch 5, E).
    m_status_message_timer = new QTimer(this);
    m_status_message_timer->setSingleShot(true);
    connect(m_status_message_timer, &QTimer::timeout, this, [this] {
        m_status_message_timeout_ms = 0;
        statusBar()->clearMessage();
    });
    qApp->installEventFilter(this);

#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
    statusBar()->addPermanentWidget(m_ai_status_label);
#endif

    createThemeSelector();
    createElevationStatusWidgets();
    if (isStartupSmokeMode()) {
        logDebug("MainWindow startup: status widgets ready after {} ms", status_timer.elapsed());
        logger::instance().flush();
    }
}

void MainWindow::createElevationStatusWidgets() {
    // Elevation status indicator
    m_elevation_label = new QWidget(this);
    auto* elev_layout = new QHBoxLayout(m_elevation_label);
    elev_layout->setContentsMargins(
        sak::ui::kMarginTight, sak::ui::kMarginNone, sak::ui::kMarginTight, sak::ui::kMarginNone);
    elev_layout->setSpacing(sak::ui::kSpacingTight);
    auto* elev_icon = new QLabel(m_elevation_label);
    auto* elev_text = new QLabel(m_elevation_label);
    const bool is_elevated = ElevationManager::isElevated();
    if (is_elevated) {
        elev_icon->setPixmap(QIcon(QStringLiteral(":/icons/icons/icons8-keyhole-shield.svg"))
                                 .pixmap(kStatusIconSize, kStatusIconSize));
        elev_text->setText(tr("Administrator"));
        m_elevation_label->setToolTip(tr("Running with administrator privileges"));
    } else {
        elev_icon->setPixmap(QIcon(QStringLiteral(":/icons/icons/icons8-lock.svg"))
                                 .pixmap(kStatusIconSize, kStatusIconSize));
        elev_text->setText(tr("Standard"));
        m_elevation_label->setToolTip(
            tr("Running as standard user. Some features will prompt "
               "for elevation."));
    }
    elev_layout->addWidget(elev_icon);
    elev_layout->addWidget(elev_text);
    statusBar()->addPermanentWidget(m_elevation_label);

    // "Restart as Administrator" button (only when not already elevated)
    if (!is_elevated) {
        auto* elevate_btn = new QPushButton(this);
        elevate_btn->setText(tr("Run as Admin"));
        elevate_btn->setToolTip(tr("Restart S.A.K. Utility with administrator privileges"));
        elevate_btn->setAccessibleName(tr("Run as Administrator"));
        elevate_btn->setFlat(true);
        elevate_btn->setCursor(Qt::PointingHandCursor);
        elevate_btn->setStyleSheet(sak::ui::compactLinkButtonStyle());
        // Relaunching ends this instance, so it asks first about running work exactly as closing
        // does, and relaunches only once that work has stopped -- the same routine every
        // elevation gate uses.
        connect(elevate_btn, &QPushButton::clicked, this, [this]() {
            std::ignore = sak::requestElevatedRestart(this);
        });
        statusBar()->addPermanentWidget(elevate_btn);
    }
}

void MainWindow::createPanels() {
    QElapsedTimer phase_timer;
    phase_timer.start();
    registerLazyToolTabs();
    logDebug("MainWindow startup: lazy tab placeholders took {} ms", phase_timer.restart());
    createHelpPanel();
    logDebug("MainWindow startup: help panel took {} ms", phase_timer.restart());
    createAboutPanel();
    logDebug("MainWindow startup: about panel took {} ms", phase_timer.restart());
    // Build each tool panel only when its tab is first activated. Connected
    // before setupLogRouting so the panel exists before onTabChanged runs.
    connect(m_tab_widget, &QTabWidget::currentChanged, this, [this](int index) {
        // currentChanged also fires while tabs are torn down during ~MainWindow
        // (panels removed/destroyed). Building a panel then would assign a member
        // unique_ptr mid-teardown; skip lazy materialization once shutting down.
        if (m_shutting_down) {
            return;
        }
        materializeTab(index);
    });
    setupLogRouting();
    updateTabShortcutHints(m_tab_widget);
    if (isAccessibilityAuditMode() || isHeadlessStartupSmokeMode()) {
        // The accessibility scan needs the full widget tree, and the startup
        // headless gate has no show event. Native smoke builds every panel
        // after the empty window is exposed, preserving constructor coverage.
        materializeAllToolTabs();
    }
}

void MainWindow::registerLazyToolTabs() {
    Q_ASSERT(m_tab_widget);
#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
    const int ai_slot = static_cast<int>(m_lazyTabs.size());
    addLazyPlaceholder("AI Assistant", kTooltipAiAssistant, ":/icons/icons/panel_ai.svg");
    m_lazyTabs.push_back({.build = [this, ai_slot] { createAiAssistantPanelTab(ai_slot); },
                          .wire = [this] { wireAiPanel(); },
                          .in_place = true});
#endif
    addLazyPlaceholder("Backup and Restore",
                       kTooltipUserMigration,
                       ":/icons/icons/panel_backup_restore.svg");
    m_lazyTabs.push_back(
        {.build = [this] { createBackupRestorePanel(); }, .wire = [this] { wireBackupPanel(); }});

    addLazyPlaceholder("File Management", kTooltipOrganizer, ":/icons/icons/panel_organizer.svg");
    m_lazyTabs.push_back({.build = [this] { createFileManagementPanel(); },
                          .wire = [this] { wireFileManagementPanels(); }});

    addLazyPlaceholder("Partition Manager",
                       "Manage disks, partitions, SMART status, cloning, migration, boot repair, "
                       "SSD optimization, and wipe operations",
                       ":/icons/icons/icons8-pm-disk.svg");
    m_lazyTabs.push_back({.build = [this] { createPartitionManagerPanel(); },
                          .wire = [this] { wirePartitionPanel(); }});

    m_slotImageFlasher = static_cast<int>(m_lazyTabs.size());
    addLazyPlaceholder("Image Flasher",
                       kTooltipImageFlasher,
                       ":/icons/icons/panel_image_flasher.svg");
    m_lazyTabs.push_back({.build = [this] { createImageFlasherPanel(); },
                          .wire = [this] { wireImageFlasherPanel(); }});

    m_slotDiagnostic = static_cast<int>(m_lazyTabs.size());
    addLazyPlaceholder("Benchmark and Diagnostics",
                       kTooltipDiagnostics,
                       ":/icons/icons/panel_diagnostic.svg");
    m_lazyTabs.push_back({.build = [this] { createDiagnosticPanel(); },
                          .wire = [this] { wireDiagnosticPanel(); },
                          .in_place = true});

    addLazyPlaceholder("Email Tools", kTooltipEmailTool, ":/icons/icons/panel_email.svg");
    m_lazyTabs.push_back(
        {.build = [this] { createEmailToolsPanel(); }, .wire = [this] { wireEmailPanels(); }});

    m_slotAppManagement = static_cast<int>(m_lazyTabs.size());
    addLazyPlaceholder("Application Management",
                       kTooltipAppManagement,
                       ":/icons/icons/panel_app_install.svg");
    m_lazyTabs.push_back({.build = [this] { createAppManagementPanel(); },
                          .wire = [this] { wireAppManagementPanels(); },
                          .in_place = true});

    addLazyPlaceholder("Network Management",
                       kTooltipNetworkManagement,
                       ":/icons/icons/panel_network.svg");
    m_lazyTabs.push_back({.build = [this] { createNetworkManagementPanel(); },
                          .wire = [this] { wireNetworkPanels(); }});
}

void MainWindow::addLazyPlaceholder(const char* title, const char* tooltip, const char* icon_path) {
    Q_ASSERT(m_tab_widget);
    auto* placeholder = new QWidget(this);
    addTabWithTooltip(m_tab_widget, placeholder, title, tooltip, icon_path);
}

void MainWindow::materializeTab(int slot) {
    if (slot < 0 || slot >= static_cast<int>(m_lazyTabs.size())) {
        return;
    }
    auto& lazy = m_lazyTabs[slot];
    if (lazy.built) {
        return;
    }
    lazy.built = true;

    QWidget* placeholder = m_tab_widget->widget(slot);
    const bool was_selected = (m_tab_widget->currentIndex() == slot);
    const int tab_count_before = m_tab_widget->count();
    QElapsedTimer build_timer;
    build_timer.start();
    lazy.build();
    if (lazy.in_place) {
        finishInPlaceLazyTab(slot, placeholder, tab_count_before, build_timer.elapsed());
        return;
    }
    if (m_tab_widget->count() != tab_count_before + 1) {
        throw std::logic_error("Lazy panel did not append exactly one tab");
    }
    QElapsedTimer transition_timer;
    transition_timer.start();
    logDebug("MainWindow: tab {} built in {} ms",
             m_tab_widget->tabText(m_tab_widget->count() - 1).toStdString(),
             build_timer.restart());
    logLazyTabTransition(slot, "build log", &transition_timer);

    // Move the freshly built tab into the placeholder's slot and drop the
    // placeholder. Signals are blocked so the restructure does not emit a storm
    // of currentChanged() while we are already inside one.
    {
        const QSignalBlocker blocker(m_tab_widget);
        const int appended = m_tab_widget->count() - 1;
        m_tab_widget->tabBar()->moveTab(appended, slot);  // real -> slot; placeholder -> slot + 1
        logLazyTabTransition(slot, "moveTab", &transition_timer);
        m_tab_widget->removeTab(slot + 1);
        logLazyTabTransition(slot, "removeTab", &transition_timer);
        // A user-activated placeholder was selected; bulk smoke/audit builds
        // hidden tabs without forcing each expensive first-show polish now.
        if (was_selected) {
            m_tab_widget->setCurrentIndex(slot);
        }
        logLazyTabTransition(slot, "selection update", &transition_timer);
    }
    if (placeholder != nullptr) {
        placeholder->deleteLater();
    }

    lazy.wire();  // Panel now occupies its final slot; safe to wire status/logs.
    logLazyTabTransition(slot, "wire", &transition_timer);
    // The rebuilt tab re-set its base tooltip; re-append the shortcut hint.
    updateTabShortcutHints(m_tab_widget);
}

void MainWindow::materializeAllToolTabs() {
    for (int slot = 0; slot < static_cast<int>(m_lazyTabs.size()); ++slot) {
        materializeTab(slot);
    }
    if (isStartupSmokeMode()) {
        qApp->setProperty("sakStartupAllPanelsBuilt", true);
        logInfo("MainWindow startup: all tool panels materialized");
        logger::instance().flush();
    }
}

void MainWindow::finishInPlaceLazyTab(int slot,
                                      QWidget* placeholder,
                                      int tab_count_before,
                                      qint64 elapsed_ms) {
    if (m_tab_widget->count() != tab_count_before || placeholder == nullptr ||
        placeholder->layout() == nullptr) {
        throw std::logic_error("In-place lazy panel did not populate its existing tab");
    }
    logDebug("MainWindow: tab {} built in {} ms",
             m_tab_widget->tabText(slot).toStdString(),
             elapsed_ms);
    if (isStartupSmokeMode()) {
        logger::instance().flush();
    }
    m_lazyTabs[slot].wire();
    updateTabShortcutHints(m_tab_widget);
}

#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
void MainWindow::createAiAssistantPanelTab(int slot) {
    if (isStartupSmokeMode()) {
        logDebug("MainWindow startup: creating AI Assistant panel");
        logger::instance().flush();
    }
    // Populate the placeholder already owned by QTabWidget. Moving a
    // populated AI tab re-polishes its entire descendant tree.
    auto* wrapper = m_tab_widget->widget(slot);
    if (wrapper == nullptr || wrapper->layout() != nullptr) {
        throw std::logic_error("AI Assistant placeholder is unavailable or already populated");
    }
    wrapper->setAccessibleName(tr("AI Assistant"));
    auto* layout = new QVBoxLayout(wrapper);
    layout->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    layout->setSpacing(ui::kSpacingNone);
    if (isStartupSmokeMode()) {
        logDebug("MainWindow startup: AI Assistant placeholder ready");
        logger::instance().flush();
    }
    m_ai_assistant_panel = std::make_unique<AiAssistantPanel>(wrapper, m_quick_actions);
    layout->addWidget(m_ai_assistant_panel.get());
    if (isStartupSmokeMode()) {
        logDebug("MainWindow startup: AI Assistant panel attached to tab");
        logger::instance().flush();
    }
}
#endif

void MainWindow::createBackupRestorePanel() {
    logDebug("MainWindow: creating Backup and Restore panel");
    m_user_migration_panel = std::make_unique<UserMigrationPanel>(*m_quick_actions, this);
    addTabWithTooltip(m_tab_widget,
                      m_user_migration_panel.get(),
                      "Backup and Restore",
                      kTooltipUserMigration,
                      ":/icons/icons/panel_backup_restore.svg");
    logDebug("MainWindow: Backup and Restore panel initialized");
}

void MainWindow::createFileManagementPanel() {
    logDebug("MainWindow: creating File Management panels");
    if (isStartupSmokeMode()) {
        logger::instance().flush();
    }
    m_organizer_panel = std::make_unique<OrganizerPanel>(this);
    if (isStartupSmokeMode()) {
        logDebug("MainWindow startup: Organizer panel constructed");
        logger::instance().flush();
    }
    m_advanced_search_panel = std::make_unique<AdvancedSearchPanel>(this);
    if (isStartupSmokeMode()) {
        logDebug("MainWindow startup: Advanced Search panel constructed");
        logger::instance().flush();
    }
    m_organizer_panel->tabWidget()->addTab(m_advanced_search_panel.get(), tr("Advanced Search"));
    clearStatusWhenSubTabChanges(m_organizer_panel->tabWidget());
    if (isStartupSmokeMode()) {
        logDebug("MainWindow startup: Advanced Search inner tab attached");
        logger::instance().flush();
    }
    addTabWithTooltip(m_tab_widget,
                      m_organizer_panel.get(),
                      "File Management",
                      kTooltipOrganizer,
                      ":/icons/icons/panel_organizer.svg");
    if (isStartupSmokeMode()) {
        logDebug("MainWindow startup: File Management outer tab attached");
        logger::instance().flush();
    }
    logDebug("MainWindow: File Management panels initialized");
}

void MainWindow::createPartitionManagerPanel() {
    logDebug("MainWindow: creating Partition Manager panel");
    m_partition_manager_panel = std::make_unique<PartitionManagerPanel>(this);
    addTabWithTooltip(m_tab_widget,
                      m_partition_manager_panel.get(),
                      "Partition Manager",
                      "Manage disks, partitions, SMART status, cloning, migration, boot repair, "
                      "SSD optimization, and wipe operations",
                      ":/icons/icons/icons8-pm-disk.svg");
    logDebug("MainWindow: Partition Manager panel initialized");
}

void MainWindow::createImageFlasherPanel() {
    logDebug("MainWindow: creating Image Flasher panel");
    m_image_flasher_panel = std::make_unique<ImageFlasherPanel>(this);
    addTabWithTooltip(m_tab_widget,
                      m_image_flasher_panel.get(),
                      "Image Flasher",
                      kTooltipImageFlasher,
                      ":/icons/icons/panel_image_flasher.svg");
    logDebug("MainWindow: Image Flasher panel initialized");
}

void MainWindow::createDiagnosticPanel() {
    logDebug("MainWindow: creating Benchmark and Diagnostics panel");
    auto* wrapper = m_tab_widget->widget(m_slotDiagnostic);
    if (wrapper == nullptr || wrapper->layout() != nullptr) {
        throw std::logic_error("Diagnostic placeholder is unavailable or already populated");
    }
    wrapper->setAccessibleName(tr("Benchmark and Diagnostics"));
    auto* layout = new QVBoxLayout(wrapper);
    layout->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    layout->setSpacing(ui::kSpacingNone);
    if (isStartupSmokeMode()) {
        logDebug("MainWindow startup: Diagnostic placeholder ready");
        logger::instance().flush();
    }
    m_diagnostic_benchmark_panel = std::make_unique<DiagnosticBenchmarkPanel>(*m_quick_actions,
                                                                              wrapper);
    layout->addWidget(m_diagnostic_benchmark_panel.get());
    logDebug("MainWindow: Benchmark and Diagnostics panel initialized");
    if (isStartupSmokeMode()) {
        logger::instance().flush();
    }
}

void MainWindow::createEmailToolsPanel() {
    logDebug("MainWindow: creating Email Tools panels");
    m_email_inspector_panel = std::make_unique<EmailInspectorPanel>(this);
    m_ost_converter_widget = std::make_unique<OstConverterWidget>(this);

    auto* email_wrapper = new QWidget(this);
    auto* email_layout = new QVBoxLayout(email_wrapper);
    email_layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    email_layout->setSpacing(ui::kSpacingDefault);

    auto email_hdr = sak::createDynamicPanelHeader(
        email_wrapper,
        QStringLiteral(":/icons/icons/panel_email.svg"),
        tr("Email Inspector"),
        tr("Offline email forensics and data extraction - inspect PST, OST, and MBOX files"),
        email_layout);

    auto* email_tabs = new QTabWidget(email_wrapper);
    email_tabs->setAccessibleName(tr("Email tools tabs"));
    email_tabs->addTab(m_email_inspector_panel.get(), tr("Email Inspector"));
    email_tabs->addTab(m_ost_converter_widget.get(), tr("OST Converter"));
    email_layout->addWidget(email_tabs, 1);
    addWrapperLogFooter(email_wrapper, email_layout);
    clearStatusWhenSubTabChanges(email_tabs);

    connect(email_tabs, &QTabWidget::currentChanged, this, [email_hdr](int index) {
        struct TabMeta {
            const char* icon;
            const char* title;
            const char* subtitle;
        };
        static constexpr std::array<TabMeta, 2> kTabs = {{
            {.icon = ":/icons/icons/panel_email.svg",
             .title = "Email Inspector",
             .subtitle = "Offline email forensics and data extraction "
                         "- inspect PST, OST, and MBOX files"},
            {.icon = ":/icons/icons/panel_email.svg",
             .title = "OST Converter",
             .subtitle = "Bulk OST/PST file conversion to MBOX"},
        }};
        if (index >= 0 && index < static_cast<int>(std::size(kTabs))) {
            const auto& m = kTabs[index];
            sak::updatePanelHeader(email_hdr,
                                   QString::fromUtf8(m.icon),
                                   QCoreApplication::translate("MainWindow", m.title),
                                   QCoreApplication::translate("MainWindow", m.subtitle));
        }
    });

    connect(m_ost_converter_widget.get(),
            &OstConverterWidget::statusMessage,
            this,
            [this](const QString& msg, int timeout_ms) {
                showPanelMessage(m_ost_converter_widget.get(), msg, timeout_ms);
            });
    connect(m_ost_converter_widget.get(),
            &OstConverterWidget::progressUpdate,
            this,
            &MainWindow::updateProgress);
    connect(m_ost_converter_widget.get(),
            &OstConverterWidget::progressReset,
            this,
            &MainWindow::resetProgress);

    addTabWithTooltip(m_tab_widget,
                      email_wrapper,
                      "Email Tools",
                      kTooltipEmailTool,
                      ":/icons/icons/panel_email.svg");
    logDebug("MainWindow: Email Tools panels initialized");
}

void MainWindow::createAppManagementPanel() {
    Q_ASSERT(m_tab_widget);
    Q_ASSERT(!m_app_installation_panel);
    logDebug("MainWindow: creating Application Management wrapper");
    auto* app_mgmt_wrapper = m_tab_widget->widget(m_slotAppManagement);
    if (app_mgmt_wrapper == nullptr || app_mgmt_wrapper->layout() != nullptr) {
        throw std::logic_error("Application Management placeholder is unavailable or populated");
    }
    app_mgmt_wrapper->setAccessibleName(tr("Application Management"));
    auto* app_mgmt_layout = new QVBoxLayout(app_mgmt_wrapper);
    app_mgmt_layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    app_mgmt_layout->setSpacing(ui::kSpacingDefault);

    auto app_hdr = sak::createDynamicPanelHeader(
        app_mgmt_wrapper,
        QStringLiteral(":/icons/icons/panel_app_install.svg"),
        tr("App Installation"),
        tr("Search, queue, and batch-install applications via Chocolatey"),
        app_mgmt_layout);

    auto* app_tabs = new QTabWidget(app_mgmt_wrapper);
    app_tabs->setAccessibleName(tr("Application management tabs"));
    app_mgmt_layout->addWidget(app_tabs, 1);
    addWrapperLogFooter(app_mgmt_wrapper, app_mgmt_layout);
    clearStatusWhenSubTabChanges(app_tabs);
    // Insert empty tab shells first; adding fully populated panels to a tab
    // widget synchronously polishes their entire descendant tree.
    QWidget* app_install_shell = addEmptyPanelTab(app_tabs, tr("App Installation"));
    QWidget* advanced_shell = addEmptyPanelTab(app_tabs, tr("Advanced Uninstall"));
    QWidget* vulnerability_shell = addEmptyPanelTab(app_tabs, tr("Vulnerability Scanner"));
    createAppManagementChildPanels(app_install_shell, advanced_shell, vulnerability_shell);

    connect(app_tabs, &QTabWidget::currentChanged, this, [this, app_hdr](int index) {
        struct TabMeta {
            const char* icon;
            const char* title;
            const char* subtitle;
        };
        static constexpr std::array<TabMeta, 3> kTabs = {{
            {.icon = ":/icons/icons/panel_app_install.svg",
             .title = "App Installation",
             .subtitle = "Search, queue, and batch-install applications via Chocolatey"},
            {.icon = ":/icons/icons/panel_uninstall.svg",
             .title = "Advanced Uninstall",
             .subtitle = "Deep application removal with registry cleanup, leftover scanning, "
                         "and batch uninstall support"},
            {.icon = ":/icons/icons/icons8-warning-shield.svg",
             .title = "Vulnerability Scanner",
             .subtitle =
                 "Check installed apps against CISA KEV, or look up one package in CISA KEV, NVD, "
                 "GitHub Advisories, and OSV"},
        }};
        if (index >= 0 && index < static_cast<int>(std::size(kTabs))) {
            const auto& m = kTabs[index];
            sak::updatePanelHeader(app_hdr,
                                   QString::fromUtf8(m.icon),
                                   QCoreApplication::translate("MainWindow", m.title),
                                   QCoreApplication::translate("MainWindow", m.subtitle));
        }
        updatePanelStatus();
    });

    logDebug("MainWindow: Application Management panels initialized");
}

void MainWindow::createAppManagementChildPanels(QWidget* app_install_shell,
                                                QWidget* advanced_shell,
                                                QWidget* vulnerability_shell) {
    logDebug("MainWindow: creating Application Management panels");
    logDebug("MainWindow: creating App Installation panel");
    if (isStartupSmokeMode()) {
        logger::instance().flush();
    }
    m_app_installation_panel = std::make_unique<AppInstallationPanel>(app_install_shell);
    app_install_shell->layout()->addWidget(m_app_installation_panel.get());
    logDebug("MainWindow: App Installation panel initialized");
    logDebug("MainWindow: creating Advanced Uninstall panel");
    if (isStartupSmokeMode()) {
        logger::instance().flush();
    }
    m_advanced_uninstall_panel = std::make_unique<AdvancedUninstallPanel>(advanced_shell);
    advanced_shell->layout()->addWidget(m_advanced_uninstall_panel.get());
    logDebug("MainWindow: Advanced Uninstall panel initialized");
    logDebug("MainWindow: creating Vulnerability Scanner panel");
    if (isStartupSmokeMode()) {
        logger::instance().flush();
    }
    m_vulnerability_panel = std::make_unique<VulnerabilityPanel>(vulnerability_shell);
    vulnerability_shell->layout()->addWidget(m_vulnerability_panel.get());
    logDebug("MainWindow: Vulnerability Scanner panel initialized");
    if (isStartupSmokeMode()) {
        logger::instance().flush();
    }
}

void MainWindow::createNetworkManagementPanel() {
    Q_ASSERT(m_tab_widget);
    Q_ASSERT(!m_network_diagnostic_panel);
    m_network_diagnostic_panel = std::make_unique<NetworkDiagnosticPanel>(*m_quick_actions, this);
    m_wifi_manager_panel = std::make_unique<WifiManagerPanel>(this);
    connect(m_wifi_manager_panel.get(),
            &WifiManagerPanel::statusMessage,
            this,
            [this](const QString& msg, int timeout_ms) {
                // Its "Scanning known Windows Wi-Fi profiles..." (no time of its own) stayed for
                // good once the result's time was up (screen check, 2027-01-01).
                showPanelMessage(m_wifi_manager_panel.get(), msg, timeout_ms);
            });

    auto* net_mgmt_wrapper = new QWidget(this);
    auto* net_mgmt_layout = new QVBoxLayout(net_mgmt_wrapper);
    net_mgmt_layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    net_mgmt_layout->setSpacing(ui::kSpacingDefault);

    auto net_hdr = sak::createDynamicPanelHeader(
        net_mgmt_wrapper,
        QStringLiteral(":/icons/icons/panel_network.svg"),
        tr("Network Diagnostics & Troubleshooting"),
        tr("Comprehensive network analysis - connectivity testing, DNS diagnostics, "
           "port scanning, bandwidth, Wi-Fi analysis, firewall auditing, and more"),
        net_mgmt_layout);

    auto* net_tabs = new QTabWidget(net_mgmt_wrapper);
    net_tabs->setAccessibleName(tr("Network management tabs"));
    net_tabs->addTab(m_network_diagnostic_panel.get(), tr("Network Diagnostics"));
    net_tabs->addTab(m_network_diagnostic_panel->adapterWidget(), tr("Network Adapters"));
    net_tabs->addTab(m_wifi_manager_panel.get(), tr("Wi-Fi Manager"));
    net_mgmt_layout->addWidget(net_tabs, 1);
    clearStatusWhenSubTabChanges(net_tabs);
    clearStatusWhenSubTabChanges(m_network_diagnostic_panel->toolTabs());
    addWrapperLogFooter(net_mgmt_wrapper, net_mgmt_layout);

    connect(net_tabs, &QTabWidget::currentChanged, this, [net_hdr](int index) {
        struct TabMeta {
            const char* icon;
            const char* title;
            const char* subtitle;
        };
        static constexpr std::array<TabMeta, 3> kTabs = {{
            {.icon = ":/icons/icons/panel_network.svg",
             .title = "Network Diagnostics & Troubleshooting",
             .subtitle = "Comprehensive network analysis "
                         "- connectivity testing, DNS diagnostics, "
                         "port scanning, bandwidth, Wi-Fi analysis, "
                         "firewall auditing, and more"},
            {.icon = ":/icons/icons/icons8-network-card.svg",
             .title = "Network Adapters",
             .subtitle = "View and manage network adapter configurations, "
                         "backup and restore adapter settings"},
            {.icon = ":/icons/icons/panel_wifi.svg",
             .title = "Wi-Fi Manager",
             .subtitle = "Manage, share, and deploy Wi-Fi network profiles"},
        }};
        if (index >= 0 && index < static_cast<int>(std::size(kTabs))) {
            const auto& m = kTabs[index];
            sak::updatePanelHeader(net_hdr,
                                   QString::fromUtf8(m.icon),
                                   QCoreApplication::translate("MainWindow", m.title),
                                   QCoreApplication::translate("MainWindow", m.subtitle));
        }
    });

    addTabWithTooltip(m_tab_widget,
                      net_mgmt_wrapper,
                      "Network Management",
                      kTooltipNetworkManagement,
                      ":/icons/icons/panel_network.svg");
}

void MainWindow::clearTabStatus() {
    m_status_message_is_work = false;
    m_status_message_timeout_ms = 0;
    if (m_status_message_timer != nullptr) {
        m_status_message_timer->stop();
    }
    statusBar()->clearMessage();
    if (m_status_label != nullptr) {
        m_status_label->setFullText(tr("Ready"));
    }
    updatePanelStatus();
}

void MainWindow::clearStatusWhenSubTabChanges(QTabWidget* sub_tabs) {
    // "Explorer loaded 6 item(s)" stayed on File Organizer and "2 adapters found" on LAN
    // Transfer (UI re-check S22).
    connect(sub_tabs, &QTabWidget::currentChanged, this, [this]() {
        if (!m_shutting_down) {
            clearTabStatus();
        }
    });
}

void MainWindow::addWrapperLogFooter(QWidget* wrapper, QVBoxLayout* layout) {
    auto* toggle = new LogToggleSwitch(tr("Log"), wrapper);
    sak::addLogFooter(layout, toggle);
    connectLogToggle(toggle);
}

void MainWindow::connectLogToggle(LogToggleSwitch* toggle) {
    if ((toggle == nullptr) || (m_logWindow == nullptr)) {
        return;
    }
    toggle->setChecked(m_logWindow->isLogVisible());
    connect(toggle, &LogToggleSwitch::toggled, m_logWindow, &DetachableLogWindow::setLogVisible);
    connect(
        m_logWindow, &DetachableLogWindow::visibilityChanged, toggle, &LogToggleSwitch::setChecked);
}

void MainWindow::loadAboutPanelIcon(QLabel* icon_label) {
    Q_ASSERT(icon_label);
    Q_ASSERT(!QCoreApplication::applicationDirPath().isEmpty());
    const QString app_dir = QCoreApplication::applicationDirPath();
    const QStringList splash_candidates = {app_dir + "/sak_splash.png",
                                           app_dir + "/resources/sak_splash.png",
                                           app_dir + "/../resources/sak_splash.png",
                                           app_dir + "/../sak_splash.png"};
    QPixmap splash_pix;
    for (const auto& path : splash_candidates) {
        if (QFileInfo::exists(path)) {
            splash_pix.load(path);
            break;
        }
    }
    if (!splash_pix.isNull()) {
        icon_label->setPixmap(
            splash_pix.scaled(kIconSize, kIconSize, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    } else {
        icon_label->setStyleSheet(ui::mainIconFallbackStyle());
    }
}

void MainWindow::createAboutPanel() {
    Q_ASSERT(m_tab_widget);
    auto* about_panel = new QWidget(this);
    auto* about_layout = new QVBoxLayout(about_panel);
    about_layout->setSpacing(ui::kSpacingLarge);
    // Every other page's margin: this one sat 4 px further in (screen check, 2027-01-01).
    about_layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);

    // Header  --  use splash screen image as icon
    auto* header_layout = new QHBoxLayout();
    auto* icon_label = new QLabel(about_panel);
    icon_label->setFixedSize(sak::kIconSize, sak::kIconSize);
    icon_label->setAccessibleName(QStringLiteral("S.A.K. Utility application icon"));
    icon_label->setAccessibleDescription(QStringLiteral("The S.A.K. Utility logo"));
    loadAboutPanelIcon(icon_label);
    header_layout->addWidget(icon_label);

    auto* title_layout = new QVBoxLayout();
    auto* title = new QLabel(QStringLiteral("<b>S.A.K. Utility</b>"), about_panel);
    title->setStyleSheet(ui::fontSizeWeightColorStyle(
        ui::kFontSizeTitle, ui::kFontWeightBold, ui::kColorTextPrimary));
    title_layout->addWidget(title);

    auto* ver = new QLabel(
        QString("Version %1 - %2").arg(get_version(), sak::readableBuildDate(get_build_date())),
        about_panel);
    ver->setStyleSheet(
        sak::ui::textColorAndFontSizeStyle(sak::ui::kColorTextMuted, sak::ui::kFontSizeBody));
    title_layout->addWidget(ver);

    header_layout->addLayout(title_layout);
    header_layout->addStretch();
    about_layout->addLayout(header_layout);

    // Tabs inside about panel  --  all use QTextBrowser for uniform look
    auto* about_tabs = new QTabWidget(about_panel);
    about_tabs->setAccessibleName(tr("About information tabs"));
    about_tabs->addTab(createHtmlPage(about_panel, kAboutTabHtml, tr("About S.A.K. Utility")),
                       QStringLiteral("About"));
    about_tabs->addTab(createHtmlPage(about_panel, kLicenseTabHtml, tr("License text")),
                       QStringLiteral("License"));
    about_tabs->addTab(createHtmlPage(about_panel, kCreditsTabHtml, tr("Third-party credits")),
                       QStringLiteral("Credits"));

    about_layout->addWidget(about_tabs);
    const QString about_icon = QStringLiteral(":/icons/icons/panel_about.svg");
    about_panel->setProperty(kTabIconPathProperty, about_icon);
    m_tab_widget->addTab(about_panel,
                         sak::tabIcon(about_icon, kTabIconSize),
                         QStringLiteral("About"));
    m_tab_widget->setIconSize(QSize(kTabIconSize, kTabIconSize));
}

void MainWindow::createHelpPanel() {
    Q_ASSERT(m_tab_widget);
    Q_ASSERT(!QCoreApplication::applicationName().isEmpty());

    auto* help_panel = new QWidget(this);
    auto* help_layout = new QVBoxLayout(help_panel);
    help_layout->setSpacing(ui::kSpacingLarge);
    help_layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);

    // Panel header -- consistent with other panels
    auto* header_widget = new QWidget(help_panel);
    auto* header_layout = new QVBoxLayout(header_widget);
    header_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    sak::createPanelHeader(header_widget,
                           QStringLiteral(":/icons/icons/panel_help.svg"),
                           tr("Help and Support"),
                           tr("Get help, report issues, or request features for S.A.K. Utility."),
                           header_layout);
    help_layout->addWidget(header_widget);

    help_layout->addLayout(createHelpRow_requestsAndBugs(help_panel));

    help_layout->addLayout(createHelpRow_wikiAndCommunity(help_panel));

    help_layout->addStretch();

    const QString help_icon = QStringLiteral(":/icons/icons/panel_help.svg");
    help_panel->setProperty(kTabIconPathProperty, help_icon);
    m_tab_widget->addTab(help_panel,
                         sak::tabIcon(help_icon, kTabIconSize),
                         QStringLiteral("Help and Support"));
    m_tab_widget->setIconSize(QSize(kTabIconSize, kTabIconSize));
}

// ============================================================================
// Help Panel -- Card Row Builders
// ============================================================================

QHBoxLayout* MainWindow::createHelpRow_requestsAndBugs(QWidget* parent) {
    Q_ASSERT(parent);

    auto* row = new QHBoxLayout();
    row->setSpacing(ui::kSpacingLarge);

    auto* feature_btn = new QPushButton(tr("Request a Feature"), parent);
    feature_btn->setMinimumHeight(sak::kButtonHeightTall);
    feature_btn->setStyleSheet(ui::kPrimaryButtonStyle);
    feature_btn->setAccessibleName(QStringLiteral("Request a Feature"));
    feature_btn->setAccessibleDescription(QStringLiteral("Submit feature request on GitHub"));
    feature_btn->setToolTip(
        QStringLiteral("Opens a GitHub issue form to submit a feature request"));
    connect(feature_btn, &QPushButton::clicked, this, [this] {
        if (auto opened = sak::openWebUrlInShell(QUrl(
                QStringLiteral("https://github.com/RandyNorthrup/S.A.K.-Utility/issues/new"
                               "?template=feature_request.yml&title=%5BFeature+Request%5D%3A+")));
            !opened) {
            sak::showOpenFailureLogged(this, opened.error());
        }
    });

    row->addWidget(createActionCard(parent,
                                    QStringLiteral(":/icons/icons/features.svg"),
                                    tr("Feature Requests"),
                                    tr("Have an idea to improve S.A.K. Utility?"
                                       " Submit a feature request on GitHub."),
                                    feature_btn)
                       .card);

    auto* bug_btn = new QPushButton(tr("Report a Bug"), parent);
    bug_btn->setMinimumHeight(sak::kButtonHeightTall);
    bug_btn->setStyleSheet(ui::kDangerButtonStyle);
    bug_btn->setAccessibleName(QStringLiteral("Report a bug on GitHub"));
    bug_btn->setToolTip(QStringLiteral("Opens a GitHub issue form to report a bug"));
    connect(bug_btn, &QPushButton::clicked, this, [this] {
        if (auto opened = sak::openWebUrlInShell(
                QUrl(QStringLiteral("https://github.com/RandyNorthrup/S.A.K.-Utility/issues/new"
                                    "?template=bug_report.yml&title=%5BBug%5D%3A+")));
            !opened) {
            sak::showOpenFailureLogged(this, opened.error());
        }
    });

    row->addWidget(createActionCard(parent,
                                    QStringLiteral(":/icons/icons/bugs.svg"),
                                    tr("Report a Bug"),
                                    tr("Found something broken? Let us know so we can fix it."),
                                    bug_btn)
                       .card);

    return row;
}

QHBoxLayout* MainWindow::createHelpRow_wikiAndCommunity(QWidget* parent) {
    Q_ASSERT(parent);

    auto* row = new QHBoxLayout();
    row->setSpacing(ui::kSpacingLarge);

    auto* wiki_btn = new QPushButton(tr("Open Help Wiki"), parent);
    wiki_btn->setMinimumHeight(sak::kButtonHeightTall);
    wiki_btn->setStyleSheet(ui::kSecondaryButtonStyle);
    wiki_btn->setAccessibleName(QStringLiteral("Open help wiki"));
    wiki_btn->setToolTip(QStringLiteral("Opens the S.A.K. Utility wiki at sakutility.com"));
    connect(wiki_btn, &QPushButton::clicked, this, [this] {
        if (auto opened =
                sak::openWebUrlInShell(QUrl(QStringLiteral("https://sakutility.com/wiki")));
            !opened) {
            sak::showOpenFailureLogged(this, opened.error());
        }
    });

    row->addWidget(createActionCard(parent,
                                    QStringLiteral(":/icons/icons/help.svg"),
                                    tr("Help & Documentation"),
                                    tr("Browse the wiki for guides, FAQ, and troubleshooting."),
                                    wiki_btn)
                       .card);

    row->addWidget(createCommunityCard(parent));

    return row;
}

QFrame* MainWindow::createCommunityCard(QWidget* parent) {
    Q_ASSERT(parent);

    auto* discord_btn = new QPushButton(tr("Join Discord"), parent);
    discord_btn->setMinimumHeight(sak::kButtonHeightTall);
    discord_btn->setStyleSheet(ui::kDiscordCompactButtonStyle);
    discord_btn->setAccessibleName(QStringLiteral("Join Discord"));
    discord_btn->setAccessibleDescription(QStringLiteral("Join S.A.K. Utility Discord server"));
    discord_btn->setToolTip(QStringLiteral("Opens the general discussion Discord channel"));
    connect(discord_btn, &QPushButton::clicked, this, [this] {
        if (auto opened =
                sak::openWebUrlInShell(QUrl(QStringLiteral("https://discord.gg/pMh2n9kSK3")));
            !opened) {
            sak::showOpenFailureLogged(this, opened.error());
        }
    });

    return createActionCard(parent,
                            QStringLiteral(":/icons/icons/discord.svg"),
                            tr("Community"),
                            tr("Join the Discord server for general discussion, help, and "
                               "announcements."),
                            discord_btn)
        .card;
}

void MainWindow::wireBackupPanel() {
    Q_ASSERT(m_user_migration_panel);
    connect(m_user_migration_panel.get(),
            &UserMigrationPanel::statusMessage,
            this,
            [this](const QString& msg) { showPanelMessage(m_user_migration_panel.get(), msg, 0); });
    connectPanelLog(m_user_migration_panel.get());
}

void MainWindow::wireFileManagementPanels() {
    Q_ASSERT(m_organizer_panel);
    connect(m_organizer_panel.get(),
            &OrganizerPanel::statusMessage,
            this,
            [this](const QString& msg, int timeout_ms) {
                showPanelMessage(m_organizer_panel.get(), msg, timeout_ms);
            });
    connect(m_organizer_panel.get(),
            &OrganizerPanel::progressUpdate,
            this,
            &MainWindow::updateProgress);
    connect(
        m_organizer_panel.get(), &OrganizerPanel::progressReset, this, &MainWindow::resetProgress);
    connect(m_advanced_search_panel.get(),
            &AdvancedSearchPanel::statusMessage,
            this,
            [this](const QString& msg, int timeout_ms) {
                showPanelMessage(m_advanced_search_panel.get(), msg, timeout_ms);
            });
    connect(m_advanced_search_panel.get(),
            &AdvancedSearchPanel::progressUpdate,
            this,
            &MainWindow::updateProgress);
    connect(m_advanced_search_panel.get(),
            &AdvancedSearchPanel::progressReset,
            this,
            &MainWindow::resetProgress);
    connectPanelLog(m_organizer_panel.get());
    connectPanelLog(m_advanced_search_panel.get());
}

void MainWindow::wirePartitionPanel() {
    Q_ASSERT(m_partition_manager_panel);
    connect(m_partition_manager_panel.get(),
            &PartitionManagerPanel::statusMessage,
            this,
            [this](const QString& msg, int timeout_ms) {
                showPanelMessage(m_partition_manager_panel.get(), msg, timeout_ms);
            });
    connect(m_partition_manager_panel.get(),
            &PartitionManagerPanel::progressUpdate,
            this,
            &MainWindow::updateProgress);
    connect(m_partition_manager_panel.get(),
            &PartitionManagerPanel::progressReset,
            this,
            &MainWindow::resetProgress);
    connectPartitionManagerNavigation();
    connectPanelLog(m_partition_manager_panel.get());
}

void MainWindow::connectPartitionManagerNavigation() {
    // Navigate by fixed lazy-tab slot: setCurrentIndex materializes the target.
    connect(m_partition_manager_panel.get(),
            &PartitionManagerPanel::openBenchmarkRequested,
            this,
            [this]() {
                if (m_slotDiagnostic >= 0) {
                    m_tab_widget->setCurrentIndex(m_slotDiagnostic);
                    updateStatus(tr("Opened Benchmark and Diagnostics for disk benchmark"),
                                 kDefaultPanelStatusTimeoutMs);
                }
            });
    connect(m_partition_manager_panel.get(),
            &PartitionManagerPanel::openImageFlasherRequested,
            this,
            [this]() {
                if (m_slotImageFlasher >= 0) {
                    m_tab_widget->setCurrentIndex(m_slotImageFlasher);
                    updateStatus(tr("Opened Image Flasher for bootable media"),
                                 kDefaultPanelStatusTimeoutMs);
                }
            });
}

void MainWindow::wireImageFlasherPanel() {
    Q_ASSERT(m_image_flasher_panel);
    connect(m_image_flasher_panel.get(),
            &ImageFlasherPanel::statusMessage,
            this,
            [this](const QString& msg) { showPanelMessage(m_image_flasher_panel.get(), msg, 0); });
    connect(m_image_flasher_panel.get(),
            &ImageFlasherPanel::progressUpdate,
            this,
            &MainWindow::updateProgress);
    connect(m_image_flasher_panel.get(),
            &ImageFlasherPanel::progressReset,
            this,
            &MainWindow::resetProgress);
    connectPanelLog(m_image_flasher_panel.get());
}

void MainWindow::wireDiagnosticPanel() {
    Q_ASSERT(m_diagnostic_benchmark_panel);
    connect(m_diagnostic_benchmark_panel.get(),
            &DiagnosticBenchmarkPanel::statusMessage,
            this,
            [this](const QString& msg, int timeout_ms) {
                showPanelMessage(m_diagnostic_benchmark_panel.get(), msg, timeout_ms);
            });
    connect(m_diagnostic_benchmark_panel.get(),
            &DiagnosticBenchmarkPanel::progressUpdate,
            this,
            &MainWindow::updateProgress);
    connect(m_diagnostic_benchmark_panel.get(),
            &DiagnosticBenchmarkPanel::progressReset,
            this,
            &MainWindow::resetProgress);
    connectPanelLog(m_diagnostic_benchmark_panel.get());
}

void MainWindow::wireEmailPanels() {
    Q_ASSERT(m_email_inspector_panel);
    connect(m_email_inspector_panel.get(),
            &EmailInspectorPanel::statusMessage,
            this,
            [this](const QString& msg, int timeout_ms) {
                showPanelMessage(m_email_inspector_panel.get(), msg, timeout_ms);
            });
    connect(m_email_inspector_panel.get(),
            &EmailInspectorPanel::progressUpdate,
            this,
            &MainWindow::updateProgress);
    connect(m_email_inspector_panel.get(),
            &EmailInspectorPanel::progressReset,
            this,
            &MainWindow::resetProgress);
    connectPanelLog(m_email_inspector_panel.get());
}

void MainWindow::wireAppManagementPanels() {
    Q_ASSERT(m_app_installation_panel);
    connect(m_app_installation_panel.get(),
            &AppInstallationPanel::statusMessage,
            this,
            [this](const QString& msg, int timeout_ms) {
                showPanelMessage(m_app_installation_panel.get(), msg, timeout_ms);
            });
    connect(m_app_installation_panel.get(),
            &AppInstallationPanel::progressUpdated,
            this,
            &MainWindow::updateProgress);
    connect(m_app_installation_panel.get(),
            &AppInstallationPanel::progressReset,
            this,
            &MainWindow::resetProgress);
    connect(m_advanced_uninstall_panel.get(),
            &AdvancedUninstallPanel::statusMessage,
            this,
            [this](const QString& msg, int timeout_ms) {
                showPanelMessage(m_advanced_uninstall_panel.get(), msg, timeout_ms);
            });
    connect(m_advanced_uninstall_panel.get(),
            &AdvancedUninstallPanel::progressUpdate,
            this,
            &MainWindow::updateProgress);
    connect(m_advanced_uninstall_panel.get(),
            &AdvancedUninstallPanel::progressReset,
            this,
            &MainWindow::resetProgress);
    connect(m_vulnerability_panel.get(),
            &VulnerabilityPanel::statusMessage,
            this,
            [this](const QString& msg, int timeout_ms) {
                showPanelMessage(m_vulnerability_panel.get(), msg, timeout_ms);
            });
    // The scan summary is the panel's status-bar section, shown while its sub-tab is.
    sak::PanelChrome* vulnerability_chrome = sak::PanelChrome::of(m_vulnerability_panel.get());
    connect(m_vulnerability_panel.get(),
            &VulnerabilityPanel::summaryStatusChanged,
            vulnerability_chrome,
            [vulnerability_chrome](const QString& summary) {
                vulnerability_chrome->setPrimary(summary);
            });
    vulnerability_chrome->setPrimary(m_vulnerability_panel->statusSummary());
    connectPanelLog(m_app_installation_panel.get());
    connectPanelLog(m_vulnerability_panel.get());
    connectPanelLog(m_advanced_uninstall_panel.get());
}

void MainWindow::wireNetworkPanels() {
    Q_ASSERT(m_network_diagnostic_panel);
    connect(m_network_diagnostic_panel.get(),
            &NetworkDiagnosticPanel::statusMessage,
            this,
            [this](const QString& msg, int timeout_ms) {
                showPanelMessage(m_network_diagnostic_panel.get(), msg, timeout_ms);
            });
    connect(m_network_diagnostic_panel.get(),
            &NetworkDiagnosticPanel::progressUpdate,
            this,
            &MainWindow::updateProgress);
    connectPanelLog(m_network_diagnostic_panel.get());
    if (m_wifi_manager_panel) {
        connectPanelLog(m_wifi_manager_panel.get());
    }
}

#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
void MainWindow::wireAiPanel() {
    if (!m_ai_assistant_panel) {
        return;
    }
    connect(m_ai_assistant_panel.get(),
            &AiAssistantPanel::statusDetailsChanged,
            this,
            [this](const QString& details) {
                if (m_ai_status_label) {
                    // The details embed run-supplied ids (workflow phase, tool command); the
                    // label's tooltip shows them literally.
                    m_ai_status_label->setFullText(details);
                }
                updateAiStatusBarVisibility();
            });
    connectPanelLog(m_ai_assistant_panel.get());
    // A timed message has the bar only up to its first permanent widget, and this label, which
    // takes the free space, left it about 77 px at 1280 px: it stands aside while one shows.
    connect(statusBar(), &QStatusBar::messageChanged, this, [this] {
        updateAiStatusBarVisibility();
    });
    updateAiStatusBarVisibility();
}
#endif

void MainWindow::updatePanelStatus() {
    if (m_shutting_down || (m_panel_status_strip == nullptr) || (m_status_label == nullptr) ||
        (m_tab_widget == nullptr)) {
        return;
    }
    sak::PanelChrome* chrome = sak::activePanelChrome(m_tab_widget->currentWidget());
    const bool has_status = (chrome != nullptr) && chrome->hasStatus();
    m_panel_status_strip->showChrome(has_status ? chrome : nullptr);
    // The panel's status stands in for "Ready"; a lasting message the panel sent stays beside it.
    const bool panel_speaks = has_status && m_status_label->fullText() == tr("Ready");
    setStatusItemVisible(m_status_label, !panel_speaks);
    setStatusItemVisible(m_panel_status_strip, has_status);
}

void MainWindow::setStatusItemVisible(QWidget* item, bool visible) {
    if (!visible) {
        item->hide();
        return;
    }
    if (statusBar()->currentMessage().isEmpty()) {
        item->show();
        return;
    }
    // A timed message has the bar and has hidden its items. Left as one the bar hid itself, this
    // one comes back with them when the message goes, rather than showing over it now.
    if (item->isHidden()) {
        item->setAttribute(Qt::WA_WState_ExplicitShowHide, false);
    }
}

#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
bool MainWindow::isAiAssistantPanelActive() const {
    return (m_tab_widget != nullptr) && m_ai_assistant_panel &&
           m_tab_widget->currentIndex() == findPanelTabIndex(m_ai_assistant_panel.get());
}

void MainWindow::updateAiStatusBarVisibility() {
    if (m_shutting_down || (m_ai_status_label == nullptr)) {
        return;
    }

    const bool active = isAiAssistantPanelActive();
    if (active && m_ai_assistant_panel) {
        const QString details = m_ai_assistant_panel->statusDetails();
        m_ai_status_label->setFullText(details);
    }
    // Worked out afresh each time, never toggled, so a message replacing a message, a message
    // clearing, or a message shown on another tab leaves it as the tab and its text say.
    m_ai_status_label->setVisible(active && !m_ai_status_label->fullText().isEmpty() &&
                                  statusBar()->currentMessage().isEmpty());
}
#endif

int MainWindow::findPanelTabIndex(QWidget* panel) const {
    Q_ASSERT(m_tab_widget);
    Q_ASSERT(panel);

    int idx = m_tab_widget->indexOf(panel);
    if (idx >= 0) {
        return idx;
    }
    // Walk up through parent widgets to find the wrapper
    // that is a direct child of the main tab widget.
    const QWidget* widget = panel->parentWidget();
    while ((widget != nullptr) && widget != m_tab_widget) {
        idx = m_tab_widget->indexOf(widget);
        if (idx >= 0) {
            return idx;
        }
        widget = widget->parentWidget();
    }
    return -1;
}

template <typename PanelT>
void MainWindow::connectPanelLog(PanelT* panel) {
    Q_ASSERT(panel);
    Q_ASSERT(m_logWindow);
    const int tab_idx = findPanelTabIndex(panel);
    connect(panel, &PanelT::logOutput, this, [this, tab_idx](const QString& msg) {
        const QString formatted = QDateTime::currentDateTime().toString("[HH:mm:ss] ") + msg;
        appendLogIfActive(tab_idx, formatted);
    });

    // A panel shown as a sub-tab has no switch of its own; its wrapper's footer holds it.
    if constexpr (requires { panel->logToggle(); }) {
        connectLogToggle(panel->logToggle());
    }
}

void MainWindow::setupLogRouting() {
    Q_ASSERT(m_tab_widget);
    Q_ASSERT(m_logWindow);

    // Switch log content when tabs change
    connect(m_tab_widget, &QTabWidget::currentChanged, this, &MainWindow::onTabChanged);

    // Re-populate log when the log window becomes visible
    connect(m_logWindow, &DetachableLogWindow::visibilityChanged, this, [this](bool visible) {
        if (visible) {
            onTabChanged(m_tab_widget->currentIndex());
        }
    });
}

void MainWindow::createThemeSelector() {
    m_theme_button = new QPushButton(this);
    m_theme_button->setFlat(true);
    m_theme_button->setCursor(Qt::PointingHandCursor);
    m_theme_button->setStyleSheet(sak::ui::compactLinkButtonStyle());
    m_theme_button->setAccessibleName(tr("Theme"));
    m_theme_button->setAccessibleDescription(tr("App theme"));
    m_theme_button->setToolTip(tr("Light, Dark, or System to follow the Windows app theme"));
    auto* menu = new QMenu(m_theme_button);
    auto* choices = new QActionGroup(menu);
    using ThemeOption = std::pair<ui::ThemePreference, QString>;
    const std::array theme_options{ThemeOption{ui::ThemePreference::System, tr("System")},
                                   ThemeOption{ui::ThemePreference::Light, tr("Light")},
                                   ThemeOption{ui::ThemePreference::Dark, tr("Dark")}};
    for (const auto& [preference, label] : theme_options) {
        QAction* action = menu->addAction(label);
        action->setCheckable(true);
        action->setData(static_cast<int>(preference));
        choices->addAction(action);
        connect(action, &QAction::triggered, this, [this, chosen = preference]() {
            ui::setThemePreference(*qApp, chosen);
            refreshThemeButton();
        });
    }
    m_theme_button->setMenu(menu);
    refreshThemeButton();
    statusBar()->addPermanentWidget(m_theme_button);
}

void MainWindow::refreshThemeButton() {
    if (m_theme_button == nullptr) {
        return;
    }
    const auto saved = static_cast<int>(ui::savedThemePreference());
    const auto actions = m_theme_button->menu()->actions();
    for (QAction* action : actions) {
        const bool current = action->data().toInt() == saved;
        action->setChecked(current);
        if (current) {
            m_theme_button->setText(tr("Theme: %1").arg(action->text()));
            m_theme_button->setAccessibleName(m_theme_button->text());
        }
    }
}

bool MainWindow::progressShowsRunningWork() const {
    return m_progress_bar != nullptr && !m_progress_bar->isHidden() &&
           (m_progress_bar->maximum() == 0 || m_progress_bar->value() < m_progress_bar->maximum());
}

void MainWindow::showPanelMessage(const QWidget* panel, const QString& message, int timeout_ms) {
    // "8 adapters found" came up on Help and Support: the scan it belongs to had outlived the visit
    // to its page (screen check, 2027-01-01). Work the progress bar shows is on every page, and so
    // is its message.
    const QWidget* page = m_tab_widget->currentWidget();
    const bool own_page = page != nullptr && (page == panel || page->isAncestorOf(panel));
    const bool progress_shown = m_progress_bar != nullptr && !m_progress_bar->isHidden();
    if (own_page || progress_shown) {
        updateStatus(message, timeout_ms > 0 ? timeout_ms : kDefaultPanelStatusTimeoutMs);
    }
}

void MainWindow::updateStatus(const QString& message, int timeout_ms) {
    if (m_status_label == nullptr) {
        return;
    }
    if (timeout_ms <= 0) {
        m_status_label->setFullText(message);
        // Whether "Ready" gives way to the panel's own status (updatePanelStatus).
        sak::PanelChromeHub::instance()->notify();
        return;
    }
    // While the bar shows work still running, the message about that work stays until the next
    // one or the end of the work: a recovery scan's ran out after 5 s and left "Ready" beside a
    // bar at 5%.
    m_status_message_is_work = progressShowsRunningWork();
    m_status_message_timeout_ms = m_status_message_is_work ? 0 : timeout_ms;
    statusBar()->showMessage(message);
    startStatusMessageTime();
}

// A message shown with a message box, before it or while it is open, is given its whole time
// once the person is back from the box: its time begins when the last modal window closes. The
// status bar's own timeout ran on behind the box (fix batch 5, E).
void MainWindow::startStatusMessageTime() {
    if (m_status_message_timer == nullptr) {
        return;
    }
    m_status_message_timer->stop();
    if (m_status_message_timeout_ms > 0 && QApplication::activeModalWidget() == nullptr) {
        m_status_message_timer->start(m_status_message_timeout_ms);
    }
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    const QEvent::Type type = event->type();
    if ((type == QEvent::Show || type == QEvent::Hide) && m_status_message_timeout_ms > 0 &&
        !m_shutting_down) {
        const auto* window = qobject_cast<const QWidget*>(watched);
        if (window != nullptr && window->isWindow() && window->isModal()) {
            // Looked at once the event is over, when Qt's list of modal windows has caught up:
            // a box closing as another opens leaves the time standing.
            QTimer::singleShot(0, this, &MainWindow::startStatusMessageTime);
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::updateProgress(int current, int maximum) {
    // Public slot, connected to ten panel signals whose counts come from parsed
    // files (a PST content count is a signed int32 read straight off disk). A
    // negative bound is not a display problem to smooth over -- it means the
    // producer's count is wrong, so say so and leave the bar showing the last
    // value it was actually given rather than a fabricated one.
    if (current < 0 || maximum < 0) {
        logError("MainWindow::updateProgress refused a negative range: current={} maximum={}",
                 current,
                 maximum);
        return;
    }
    if (m_progress_bar == nullptr) {
        return;
    }

    m_progress_bar->setMaximum(maximum);
    m_progress_bar->setValue(current);

    // Auto-show when work starts, auto-hide when complete
    if (current == 0 && maximum == 0) {
        // Indeterminate progress (busy indicator)
        m_progress_bar->setVisible(true);
    } else if (current >= maximum && maximum > 0) {
        // The work is over, so its message goes; the result that follows takes its own time.
        if (m_status_message_is_work) {
            m_status_message_is_work = false;
            statusBar()->clearMessage();
        }
        // Hide after a brief delay so the user sees 100%
        QTimer::singleShot(sak::kTimerProgressCompleteHoldMs,
                           this,
                           &MainWindow::hideProgressBarIfComplete);
    } else if (maximum > 0) {
        m_progress_bar->setVisible(true);
    }
}

void MainWindow::bringToFront() {
    if (!isVisible()) {
        return;
    }
    setWindowState((windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
    raise();
    activateWindow();
    // The second launch gave this process the right to take the foreground
    // (AllowSetForegroundWindow); activateWindow alone only flashes the taskbar button while
    // another process is in front.
    ::SetForegroundWindow(reinterpret_cast<HWND>(winId()));
}

void MainWindow::hideProgressBarIfComplete() {
    if ((m_progress_bar != nullptr) && m_progress_bar->value() >= m_progress_bar->maximum()) {
        m_progress_bar->setVisible(false);
    }
}

// Fix batch 5 (F): the bar's one way to end was its maximum, so Offline Deploy's refusal ended
// it at 100% though nothing had started, and (0, 0), sent to hide it, left it busy.
void MainWindow::resetProgress() {
    if (m_progress_bar == nullptr) {
        return;
    }
    m_progress_bar->setVisible(false);
    m_progress_bar->setRange(0, 1);
    m_progress_bar->setValue(0);
    // The work is over, so a message about it goes, as at its end.
    if (m_status_message_is_work) {
        m_status_message_is_work = false;
        statusBar()->clearMessage();
    }
}

void MainWindow::appendLogIfActive(int tab_idx, const QString& formatted) {
    // m_panelLogs is declared last and destroyed first; a panel destructor that
    // emits logOutput during ~MainWindow would write into a destroyed QMap.
    if (m_shutting_down) {
        return;
    }
    Q_ASSERT(m_tab_widget);
    QStringList& lines = m_panelLogs[tab_idx];
    lines.append(formatted);
    // Bound the per-tab backing store: evict the oldest lines once the cap is exceeded so
    // heavy untrusted output cannot grow this map without limit for the life of the session.
    if (lines.size() > kMaxPanelLogLines) {
        const qsizetype overflow = lines.size() - kMaxPanelLogLines;
        lines.erase(lines.cbegin(), lines.cbegin() + overflow);
    }
    if (m_tab_widget->currentIndex() == tab_idx && m_logWindow->isLogVisible()) {
        // Literal text, laid out as replaceLog() lays it out when the tab is shown again.
        m_logWindow->appendLine(formatted);
    }
}

void MainWindow::onTabChanged(int index) {
    if (m_shutting_down) {
        return;
    }
    Q_ASSERT(m_tab_widget);
    Q_ASSERT(index >= -1 && index < m_tab_widget->count());
#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
    updateAiStatusBarVisibility();
#endif
    // A message belongs to the tab that sent it: "Explorer loaded 6 item(s)" stayed on Help.
    clearTabStatus();
    if (m_logWindow == nullptr) {
        return;
    }

    // Show the active panel's accumulated log. A hidden log window is left alone; it is refilled
    // when it is shown (visibilityChanged, setupLogRouting).
    m_logWindow->replaceLog(m_panelLogs.value(index));
}

void MainWindow::createKeyboardShortcuts() {
    Q_ASSERT(m_logWindow);
    Q_ASSERT(m_tab_widget);
    createTabNavigationShortcuts();

    // Ctrl+Shift+L: Toggle log panel visibility. Plain Ctrl+L belongs to the
    // File Explorer omnibar (Files EditPathAction).
    connect(addWindowShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+L"))),
            &QShortcut::activated,
            this,
            [this]() {
                if (m_logWindow) {
                    m_logWindow->setLogVisible(!m_logWindow->isLogVisible());
                }
            });

    // A panel's own shortcut wins while focus is inside that panel. The File Explorer binds
    // Ctrl+1..9, Ctrl+Tab and Ctrl+Shift+Tab to its own tabs and Ctrl+Shift+1..6 to its layouts
    // (the Files bindings). Two enabled shortcuts on one sequence are ambiguous to Qt, which
    // then fires neither, so each window shortcut steps aside while the focused panel binds
    // the same sequence and comes back when focus leaves it.
    m_focus_connection =
        connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
            yieldShortcutsToFocusedPanel(now);
        });
}

void MainWindow::createTabNavigationShortcuts() {
    const int tab_count = m_tab_widget->count();

    // Tab navigation: Ctrl+1..9 switches to tab index 0..8
    for (int i = 0; i < qMin(tab_count, kDirectTabShortcutCount); ++i) {
        connect(addWindowShortcut(QKeySequence(Qt::CTRL | static_cast<Qt::Key>(Qt::Key_1 + i))),
                &QShortcut::activated,
                this,
                [this, i]() { m_tab_widget->setCurrentIndex(i); });
    }

    // Ctrl+0: switches to tab index 9 (10th tab) -- browser convention
    if (tab_count > kTenthTabIndex) {
        connect(addWindowShortcut(QKeySequence(Qt::CTRL | Qt::Key_0)),
                &QShortcut::activated,
                this,
                [this]() { m_tab_widget->setCurrentIndex(kTenthTabIndex); });
    }

    // Ctrl+Shift+1..5: switches to tab index 10..14 (tabs beyond 10)
    for (int i = 0; i < qMin(tab_count - kTabShortcutBaseOffset, kShiftTabShortcutCount); ++i) {
        const int tab_idx = kTabShortcutBaseOffset + i;
        if (tab_idx >= tab_count) {
            break;
        }
        connect(addWindowShortcut(
                    QKeySequence(Qt::CTRL | Qt::SHIFT | static_cast<Qt::Key>(Qt::Key_1 + i))),
                &QShortcut::activated,
                this,
                [this, tab_idx]() { m_tab_widget->setCurrentIndex(tab_idx); });
    }

    // Ctrl+Tab / Ctrl+Shift+Tab: cycle through tabs
    connect(addWindowShortcut(QKeySequence(Qt::CTRL | Qt::Key_Tab)),
            &QShortcut::activated,
            this,
            [this]() {
                const int next = (m_tab_widget->currentIndex() + 1) % m_tab_widget->count();
                m_tab_widget->setCurrentIndex(next);
            });
    connect(addWindowShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab)),
            &QShortcut::activated,
            this,
            [this]() {
                const int prev = (m_tab_widget->currentIndex() - 1 + m_tab_widget->count()) %
                                 m_tab_widget->count();
                m_tab_widget->setCurrentIndex(prev);
            });
}

QShortcut* MainWindow::addWindowShortcut(const QKeySequence& sequence) {
    auto* shortcut = new QShortcut(sequence, this);
    shortcut->setContext(Qt::ApplicationShortcut);
    m_window_shortcuts.append(shortcut);
    return shortcut;
}

void MainWindow::loadWindowState() {
    Q_ASSERT(m_tab_widget);
    const auto& config = ConfigManager::instance();
    restoreGeometry(config.getWindowGeometry());
    restoreState(config.getWindowState());

    // Always start on the first registered panel. With AI enabled this is AI Assistant.
    m_tab_widget->setCurrentIndex(0);
}

void MainWindow::saveWindowState() {
    auto& config = ConfigManager::instance();
    config.setWindowGeometry(saveGeometry());
    config.setWindowState(saveState());
}

void MainWindow::closeEvent(QCloseEvent* event) {
    Q_ASSERT(event);
    // With long work running, ask first; on the go-ahead the guard cancels it cooperatively
    // and closes the window once it has stopped (owner decision 2026-10-24).
    if (m_exit_guard != nullptr && !m_exit_guard->proceedNowOrAfterCancelling(
                                       RunningWorkExitGuard::Intent::Exit, [this]() { close(); })) {
        event->ignore();
        return;
    }
    event->accept();
}

void MainWindow::moveEvent(QMoveEvent* event) {
    Q_ASSERT(event);
    QMainWindow::moveEvent(event);
    if (m_logWindow != nullptr) {
        m_logWindow->repositionIfAnchored();
    }
}

void MainWindow::resizeEvent(QResizeEvent* event) {
    Q_ASSERT(event);
    QMainWindow::resizeEvent(event);
    if (m_logWindow != nullptr) {
        m_logWindow->repositionIfAnchored();
    }
    // Scroll buttons may appear/disappear on resize
    QTimer::singleShot(0, this, &MainWindow::applyTabBarChevrons);
}

void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (m_lazyDefaultBuilt) {
        return;
    }
    m_lazyDefaultBuilt = true;
    // Let the empty shell paint first. Native smoke still constructs every
    // panel before its success marker; ordinary startup builds the selected tab.
    QTimer::singleShot(0, this, [this]() {
        if (isStartupSmokeMode()) {
            materializeAllToolTabs();
        } else {
            materializeTab(m_tab_widget->currentIndex());
        }
    });
}

void MainWindow::changeEvent(QEvent* event) {
    QMainWindow::changeEvent(event);
    // A theme change re-sets this window's palette (applyWindows11Theme). The About and License
    // browsers carry the theme in their HTML, and the tab-scroll chevrons in their icons.
    if (event->type() == QEvent::PaletteChange) {
        applyThemedHtmlBrowsers(this);
        applyTabBarChevrons();
        refreshTabIcons();
        refreshThemeButton();
    }
}

void MainWindow::refreshTabIcons() {
    if (m_tab_widget == nullptr) {
        return;
    }
    for (int index = 0; index < m_tab_widget->count(); ++index) {
        const QWidget* page = m_tab_widget->widget(index);
        const QString path = page != nullptr ? page->property(kTabIconPathProperty).toString()
                                             : QString();
        if (!path.isEmpty()) {
            m_tab_widget->setTabIcon(index, sak::tabIcon(path, kTabIconSize));
        }
    }
}

void MainWindow::applyTabBarChevrons() {
    if (m_tab_widget == nullptr) {
        return;
    }

    const auto buttons = m_tab_widget->tabBar()->findChildren<QToolButton*>();
    for (auto* btn : buttons) {
        const Qt::ArrowType arrow_type = btn->arrowType();
        QString direction = btn->property(kTabScrollDirectionProperty).toString();
        if (arrow_type == Qt::LeftArrow) {
            direction = QString::fromLatin1(kTabScrollDirectionLeft);
        } else if (arrow_type == Qt::RightArrow) {
            direction = QString::fromLatin1(kTabScrollDirectionRight);
        } else if (direction.isEmpty()) {
            direction = btn == buttons.value(0) ? QString::fromLatin1(kTabScrollDirectionLeft)
                                                : QString::fromLatin1(kTabScrollDirectionRight);
        }
        btn->setProperty(kTabScrollDirectionProperty, direction);
        btn->setObjectName(QString::fromLatin1(kTabScrollButtonObjectName));
        btn->setArrowType(Qt::NoArrow);
        btn->setText(QString());
        btn->setAutoRaise(false);
        btn->setFixedSize(ui::kUiTabScrollButtonWidth, ui::kUiTabScrollButtonHeight);
        btn->setIconSize(QSize(ui::kUiTabScrollIconSize, ui::kUiTabScrollIconSize));
        btn->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        btn->setStyleSheet(ui::tabScrollButtonStyle());
        if (direction == QLatin1String(kTabScrollDirectionLeft)) {
            btn->setIcon(ui::selectorChevronLeftToolButtonIcon());
            btn->setToolTip(tr("Scroll tabs left"));
            btn->setAccessibleName(tr("Scroll tabs left"));
        } else {
            btn->setIcon(ui::selectorChevronRightToolButtonIcon());
            btn->setToolTip(tr("Scroll tabs right"));
            btn->setAccessibleName(tr("Scroll tabs right"));
        }
        btn->setToolButtonStyle(Qt::ToolButtonIconOnly);
    }
}

void MainWindow::yieldShortcutsToFocusedPanel(const QWidget* focus) {
    for (QShortcut* shortcut : std::as_const(m_window_shortcuts)) {
        shortcut->setEnabled(!focusedPanelOwnsSequence(focus, this, shortcut->key()));
    }
}

}  // namespace sak
