// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file network_diagnostic_report_generator.cpp
/// @brief HTML/JSON diagnostic report generation

#include "sak/network_diagnostic_report_generator.h"

#include "sak/app_paths.h"
#include "sak/io_write_utils.h"
#include "sak/report_style_constants.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

#include <array>
#include <tuple>

namespace sak {

namespace {
constexpr auto kReportTitle = "S.A.K. Utility -- Network Diagnostic Report";
constexpr qint64 kBitsPerMegabit = 1'000'000;
constexpr int kReportMetricPrecision = 2;
constexpr int kPortBannerPreviewLength = 80;
constexpr int kWifiStrongSignalRssiDbm = -50;
constexpr int kWifiUsableSignalRssiDbm = -70;
}  // namespace

NetworkDiagnosticReportGenerator::NetworkDiagnosticReportGenerator(QObject* parent)
    : QObject(parent) {}

void NetworkDiagnosticReportGenerator::setTechnicianName(const QString& name) {
    m_technicianName = name;
}

void NetworkDiagnosticReportGenerator::setTicketNumber(const QString& ticket) {
    m_ticketNumber = ticket;
}

void NetworkDiagnosticReportGenerator::setNotes(const QString& notes) {
    m_notes = notes;
}

void NetworkDiagnosticReportGenerator::setIncludedSections(const QSet<Section>& sections) {
    m_sections = sections;
}

void NetworkDiagnosticReportGenerator::setNotRunSections(const QSet<Section>& sections) {
    m_notRunSections = sections;
}

void NetworkDiagnosticReportGenerator::setAdapterData(const QVector<NetworkAdapterInfo>& adapters) {
    m_adapters = adapters;
}

void NetworkDiagnosticReportGenerator::setPingData(const PingResult& result) {
    m_pingResult = result;
}

void NetworkDiagnosticReportGenerator::setTracerouteData(const TracerouteResult& result) {
    m_tracerouteResult = result;
}

void NetworkDiagnosticReportGenerator::setDnsData(const QVector<DnsQueryResult>& results) {
    m_dnsResults = results;
}

void NetworkDiagnosticReportGenerator::setPortScanData(const QVector<PortScanResult>& results) {
    m_portScanResults = results;
}

void NetworkDiagnosticReportGenerator::setBandwidthData(const BandwidthTestResult& result) {
    m_bandwidthResult = result;
}

void NetworkDiagnosticReportGenerator::setWiFiData(const QVector<WiFiNetworkInfo>& networks) {
    m_wifiNetworks = networks;
}
void NetworkDiagnosticReportGenerator::setFirewallData(const QVector<FirewallRule>& rules,
                                                       const QVector<FirewallConflict>& conflicts,
                                                       const QVector<FirewallGap>& gaps) {
    m_firewallRules = rules;
    m_firewallConflicts = conflicts;
    m_firewallGaps = gaps;
}

void NetworkDiagnosticReportGenerator::setConnectionData(
    const QVector<ConnectionInfo>& connections) {
    m_connections = connections;
}

void NetworkDiagnosticReportGenerator::setShareData(const QVector<NetworkShareInfo>& shares) {
    m_shares = shares;
}

void NetworkDiagnosticReportGenerator::generateHtml(const QString& outputPath) {
    // The report is staged under a random name in its folder, held without following a link,
    // and renamed into place by publish(), so a failed or short write never truncates a
    // pre-existing report. The QTextStream must be flushed AND destroyed BEFORE publish() --
    // the previous code closed the file while the still-live stream held buffered data, then
    // always emitted success regardless (B9-12).
    auto file = sak::app_paths::stageFile(outputPath);
    if (!file) {
        Q_EMIT errorOccurred(QStringLiteral("Cannot write to %1").arg(outputPath));
        return;
    }
    file->device().setTextModeEnabled(true);  // CRLF line ends, as before
    {
        QTextStream out(&file->device());
        out << toHtml();
        out.flush();
        if (out.status() != QTextStream::Status::Ok) {
            Q_EMIT errorOccurred(QStringLiteral("Incomplete write to %1").arg(outputPath));
            return;
        }
    }
    if (!file->publish(sak::no_follow::Publish::ReplaceName)) {
        Q_EMIT errorOccurred(QStringLiteral("Could not finalize %1").arg(outputPath));
        return;
    }
    Q_EMIT reportGenerated(outputPath);
}

void NetworkDiagnosticReportGenerator::generateJson(const QString& outputPath) {
    auto file = sak::app_paths::stageFile(outputPath);
    if (!file) {
        Q_EMIT errorOccurred(QStringLiteral("Cannot write to %1").arg(outputPath));
        return;
    }
    file->device().setTextModeEnabled(true);  // CRLF line ends, as before

    if (!sak::writeFully(file->device(), toJson().toUtf8())) {
        Q_EMIT errorOccurred(QStringLiteral("Incomplete write to %1").arg(outputPath));
        return;
    }
    if (!file->publish(sak::no_follow::Publish::ReplaceName)) {
        Q_EMIT errorOccurred(QStringLiteral("Could not finalize %1").arg(outputPath));
        return;
    }

    Q_EMIT reportGenerated(outputPath);
}

QString NetworkDiagnosticReportGenerator::toHtml() const {
    QString html;
    html += buildHtmlHeader();

    appendHtmlSections(html);

    html += buildHtmlFooter();
    return html;
}

QString NetworkDiagnosticReportGenerator::buildHtmlHeader() const {
    QString html;
    html += QString::fromLatin1(report::kHtmlReportDocumentOpen).arg(QLatin1String(kReportTitle));
    html += report::enterpriseReportStyleSheet();
    html += QString::fromLatin1(report::kHtmlReportBodyOpen);
    html += QStringLiteral("<h1>%1</h1>\n").arg(QLatin1String(kReportTitle));

    // Meta information
    html += QStringLiteral("<div class=\"meta\">\n");
    html += QStringLiteral("<p><b>Generated:</b> %1</p>\n")
                .arg(QDateTime::currentDateTime().toString(Qt::ISODate));

    if (!m_technicianName.isEmpty()) {
        html +=
            QStringLiteral("<p><b>Technician:</b> %1</p>\n").arg(m_technicianName.toHtmlEscaped());
    }
    if (!m_ticketNumber.isEmpty()) {
        html += QStringLiteral("<p><b>Ticket:</b> %1</p>\n").arg(m_ticketNumber.toHtmlEscaped());
    }
    if (!m_notes.isEmpty()) {
        html += QStringLiteral("<p><b>Notes:</b> %1</p>\n").arg(m_notes.toHtmlEscaped());
    }
    html += QStringLiteral("</div>\n");

    return html;
}

QString NetworkDiagnosticReportGenerator::buildAdapterSection() const {
    QString html;
    html += QStringLiteral("<h2>Network Adapters</h2>\n");
    html += QStringLiteral(
        "<table>\n<tr><th>Name</th><th>Type</th><th>Status</th>"
        "<th>IP Address</th><th>MAC</th><th>Speed</th></tr>\n");

    for (const auto& a : m_adapters) {
        const auto status = a.isConnected
                                ? QStringLiteral("<span class=\"success\">Connected</span>")
                                : QStringLiteral("<span class=\"error\">Disconnected</span>");
        const auto ip = a.ipv4Addresses.isEmpty() ? QStringLiteral("--") : a.ipv4Addresses.first();
        const auto speed = a.linkSpeedBps > 0
                               ? QStringLiteral("%1 Mbps").arg(a.linkSpeedBps / kBitsPerMegabit)
                               : QStringLiteral("--");

        // status/speed are our own generated markup; every upstream-derived field
        // (name/type/ip/mac) is HTML-escaped so a malformed value cannot inject markup.
        html += QStringLiteral(
                    "<tr><td>%1</td><td>%2</td><td>%3</td>"
                    "<td>%4</td><td>%5</td><td>%6</td></tr>\n")
                    .arg(a.name.toHtmlEscaped(),
                         adapterTypeLabel(a.adapterType).toHtmlEscaped(),
                         status,
                         ip.toHtmlEscaped(),
                         a.macAddress.toHtmlEscaped(),
                         speed);
    }
    html += QStringLiteral("</table>\n");
    return html;
}

QString NetworkDiagnosticReportGenerator::buildPingSection() const {
    QString html;
    html +=
        QStringLiteral("<h2>Ping Results -- %1</h2>\n").arg(m_pingResult.target.toHtmlEscaped());

    const auto lossClass = m_pingResult.lossPercent > 5.0
                               ? QStringLiteral("error")
                               : (m_pingResult.lossPercent > 0.0 ? QStringLiteral("warning")
                                                                 : QStringLiteral("success"));

    html += QStringLiteral(
                "<div class=\"stat-box\">"
                "Sent: %1 | Received: %2 | Lost: %3 "
                "(<span class=\"%4\">%5%</span>)<br>"
                "Min: %6 ms | Max: %7 ms | Avg: %8 ms | Jitter: %9 ms"
                "</div>\n")
                .arg(m_pingResult.sent)
                .arg(m_pingResult.received)
                .arg(m_pingResult.lost)
                .arg(lossClass)
                .arg(m_pingResult.lossPercent, 0, 'f', 1)
                .arg(m_pingResult.minRtt, 0, 'f', 1)
                .arg(m_pingResult.maxRtt, 0, 'f', 1)
                .arg(m_pingResult.avgRtt, 0, 'f', 1)
                .arg(m_pingResult.jitter, 0, 'f', kReportMetricPrecision);

    return html;
}

QString NetworkDiagnosticReportGenerator::buildTracerouteSection() const {
    QString html;
    html += QStringLiteral("<h2>Traceroute -- %1</h2>\n")
                .arg(m_tracerouteResult.target.toHtmlEscaped());

    html += QStringLiteral(
        "<table>\n<tr><th>Hop</th><th>IP</th><th>Hostname</th>"
        "<th>RTT 1</th><th>RTT 2</th><th>RTT 3</th><th>Avg</th></tr>\n");

    for (const auto& hop : m_tracerouteResult.hops) {
        if (hop.timedOut) {
            html += QStringLiteral(
                        "<tr><td>%1</td><td colspan=\"6\" class=\"warning\">"
                        "* * * Request timed out</td></tr>\n")
                        .arg(hop.hopNumber);
        } else {
            const QString host = hop.hostname.isEmpty() ? QStringLiteral("--")
                                                        : hop.hostname.toHtmlEscaped();
            html += QStringLiteral(
                        "<tr><td>%1</td><td>%2</td><td>%3</td>"
                        "<td>%4 ms</td><td>%5 ms</td><td>%6 ms</td>"
                        "<td>%7 ms</td></tr>\n")
                        .arg(hop.hopNumber)
                        .arg(hop.ipAddress.toHtmlEscaped())
                        .arg(host)
                        .arg(hop.rtt1Ms, 0, 'f', 1)
                        .arg(hop.rtt2Ms, 0, 'f', 1)
                        .arg(hop.rtt3Ms, 0, 'f', 1)
                        .arg(hop.avgRttMs, 0, 'f', 1);
        }
    }
    html += QStringLiteral("</table>\n");
    return html;
}

QString NetworkDiagnosticReportGenerator::buildDnsSection() const {
    QString html;
    html += QStringLiteral("<h2>DNS Query Results</h2>\n");

    for (const auto& r : m_dnsResults) {
        const auto statusClass = r.success ? QStringLiteral("success") : QStringLiteral("error");
        const auto statusText = r.success ? QStringLiteral("OK") : QStringLiteral("FAILED");

        html += QStringLiteral("<h3>%1 (%2) via %3 -- <span class=\"%4\">%5</span> (%6 ms)</h3>\n")
                    .arg(r.queryName.toHtmlEscaped(),
                         r.recordType.toHtmlEscaped(),
                         r.dnsServer.toHtmlEscaped(),
                         statusClass,
                         statusText)
                    .arg(r.responseTimeMs, 0, 'f', 1);

        if (!r.answers.isEmpty()) {
            html += QStringLiteral("<ul>\n");
            for (const auto& answer : r.answers) {
                html += QStringLiteral("<li>%1</li>\n").arg(answer.toHtmlEscaped());
            }
            html += QStringLiteral("</ul>\n");
        }
    }
    return html;
}

QString NetworkDiagnosticReportGenerator::buildPortScanSection() const {
    QString html;
    html += QStringLiteral("<h2>Port Scan Results</h2>\n");

    int openCount = 0;
    int closedCount = 0;
    int filteredCount = 0;
    int errorCount = 0;
    for (const auto& r : m_portScanResults) {
        switch (r.state) {
        case PortScanResult::State::Open:
            ++openCount;
            break;
        case PortScanResult::State::Closed:
            ++closedCount;
            break;
        case PortScanResult::State::Filtered:
            ++filteredCount;
            break;
        case PortScanResult::State::Error:
            ++errorCount;
            break;
        }
    }

    // Surface errored probes. A wholly-failed scan (every probe State::Error, also
    // the default-constructed state) otherwise reads as "Open: 0 | Closed: 0 |
    // Filtered: 0" as though every port were confirmed unreachable -- the error
    // count is the honest signal that the scan itself did not run.
    html += QStringLiteral(
                "<div class=\"stat-box\">Open: %1 | Closed: %2 | Filtered: %3 | Errors: %4</div>\n")
                .arg(openCount)
                .arg(closedCount)
                .arg(filteredCount)
                .arg(errorCount);

    html += QStringLiteral(
        "<table>\n<tr><th>Port</th><th>State</th><th>Service</th>"
        "<th>Response</th><th>Banner</th></tr>\n");

    for (const auto& r : m_portScanResults) {
        if (r.state != PortScanResult::State::Open) {
            continue;  // Only show open ports in report
        }

        html += QStringLiteral(
                    "<tr><td>%1</td><td class=\"success\">Open</td>"
                    "<td>%2</td><td>%3 ms</td><td>%4</td></tr>\n")
                    .arg(r.port)
                    .arg(r.serviceName.toHtmlEscaped())
                    .arg(r.responseTimeMs, 0, 'f', 1)
                    .arg(r.banner.left(kPortBannerPreviewLength).toHtmlEscaped());
    }
    html += QStringLiteral("</table>\n");
    return html;
}

QString NetworkDiagnosticReportGenerator::buildBandwidthSection() const {
    QString html;
    html += QStringLiteral("<h2>Bandwidth Test Results</h2>\n");

    const bool is_lan = m_bandwidthResult.mode == BandwidthTestResult::TestMode::LanIperf3;
    const auto modeStr = is_lan ? QStringLiteral("LAN (iPerf3)") : QStringLiteral("WAN (HTTP)");

    // An HTTP speed test measures no jitter or loss: it reports its latency instead, and printing
    // the iPerf3 fields for it would state zeros nothing measured.
    QString detail;
    if (is_lan) {
        detail = QStringLiteral("Jitter: %1 ms | Packet Loss: %2%")
                     .arg(m_bandwidthResult.jitterMs, 0, 'f', kReportMetricPrecision)
                     .arg(m_bandwidthResult.packetLossPercent, 0, 'f', kReportMetricPrecision);
    } else if (m_bandwidthResult.latencyMs < 0.0) {
        detail = QStringLiteral("Latency: unknown");
    } else {
        detail = QStringLiteral("Latency: %1 ms")
                     .arg(m_bandwidthResult.latencyMs, 0, 'f', kReportMetricPrecision);
    }

    html += QStringLiteral(
                "<div class=\"stat-box\">"
                "Mode: %1 | Target: %2<br>"
                "Download: <b>%3 Mbps</b> | Upload: <b>%4 Mbps</b><br>"
                "%5"
                "</div>\n")
                .arg(modeStr, m_bandwidthResult.target.toHtmlEscaped())
                .arg(m_bandwidthResult.downloadMbps, 0, 'f', kReportMetricPrecision)
                .arg(m_bandwidthResult.uploadMbps, 0, 'f', kReportMetricPrecision)
                .arg(detail);

    return html;
}

QString NetworkDiagnosticReportGenerator::buildWiFiSection() const {
    QString html;
    html += QStringLiteral("<h2>Wi-Fi Analysis</h2>\n");
    html += QStringLiteral(
        "<table>\n<tr><th>SSID</th><th>BSSID</th><th>Signal</th>"
        "<th>Channel</th><th>Band</th><th>Security</th><th>Vendor</th></tr>\n");

    for (const auto& net : m_wifiNetworks) {
        const auto signalClass = (net.rssiDbm >= kWifiStrongSignalRssiDbm)
                                     ? QStringLiteral("success")
                                 : (net.rssiDbm >= kWifiUsableSignalRssiDbm)
                                     ? QStringLiteral("warning")
                                     : QStringLiteral("error");

        const auto connected = net.isConnected ? QStringLiteral(" *") : QString();

        html +=
            QStringLiteral(
                "<tr><td>%1%2</td><td>%3</td>"
                "<td class=\"%4\">%5 dBm (%6%)</td>"
                "<td>%7</td><td>%8</td><td>%9</td><td>%10</td></tr>\n")
                .arg(net.ssid.toHtmlEscaped(), connected, net.bssid.toHtmlEscaped(), signalClass)
                .arg(net.rssiDbm)
                .arg(net.signalQuality)
                .arg(net.channelNumber)
                .arg(net.band.toHtmlEscaped(),
                     net.authentication.toHtmlEscaped(),
                     net.apVendor.toHtmlEscaped());
    }
    html += QStringLiteral("</table>\n");
    return html;
}

QString NetworkDiagnosticReportGenerator::buildFirewallSection() const {
    QString html;
    html += QStringLiteral("<h2>Firewall Audit</h2>\n");

    // Rule summary
    int enabledInbound = 0;
    int enabledOutbound = 0;
    int blockRules = 0;
    for (const auto& rule : m_firewallRules) {
        if (!rule.enabled) {
            continue;
        }
        if (rule.direction == FirewallRule::Direction::Inbound) {
            ++enabledInbound;
        } else {
            ++enabledOutbound;
        }
        if (rule.action == FirewallRule::Action::Block) {
            ++blockRules;
        }
    }

    html += QStringLiteral(
                "<div class=\"stat-box\">"
                "Total Rules: %1 | Inbound: %2 | Outbound: %3 | Block Rules: %4"
                "</div>\n")
                .arg(m_firewallRules.size())
                .arg(enabledInbound)
                .arg(enabledOutbound)
                .arg(blockRules);

    // Conflicts
    if (!m_firewallConflicts.isEmpty()) {
        html += QStringLiteral("<h3 class=\"warning\">Conflicts (%1)</h3>\n<ul>\n")
                    .arg(m_firewallConflicts.size());
        for (const auto& c : m_firewallConflicts) {
            html += QStringLiteral("<li>%1</li>\n").arg(c.conflictDescription.toHtmlEscaped());
        }
        html += QStringLiteral("</ul>\n");
    }

    // Gaps
    if (!m_firewallGaps.isEmpty()) {
        html += QStringLiteral("<h3>Coverage Gaps (%1)</h3>\n<ul>\n").arg(m_firewallGaps.size());
        for (const auto& g : m_firewallGaps) {
            html += QStringLiteral("<li><b>%1</b> -- %2</li>\n")
                        .arg(g.description.toHtmlEscaped(), g.recommendation.toHtmlEscaped());
        }
        html += QStringLiteral("</ul>\n");
    }

    return html;
}

QString NetworkDiagnosticReportGenerator::buildConnectionSection() const {
    QString html;
    html += QStringLiteral("<h2>Active Connections</h2>\n");

    int tcpCount = 0;
    int udpCount = 0;
    int established = 0;
    for (const auto& c : m_connections) {
        if (c.protocol == ConnectionInfo::Protocol::TCP) {
            ++tcpCount;
        } else {
            ++udpCount;
        }
        if (c.state == QStringLiteral("ESTABLISHED")) {
            ++established;
        }
    }

    html += QStringLiteral(
                "<div class=\"stat-box\">"
                "Total: %1 | TCP: %2 | UDP: %3 | Established: %4"
                "</div>\n")
                .arg(m_connections.size())
                .arg(tcpCount)
                .arg(udpCount)
                .arg(established);

    html += QStringLiteral(
        "<table>\n<tr><th>Protocol</th><th>Local</th><th>Remote</th>"
        "<th>State</th><th>Process</th></tr>\n");

    // Only show first 100 to avoid huge reports
    const int limit = static_cast<int>(qMin(m_connections.size(), 100));
    for (int i = 0; i < limit; ++i) {
        const auto& c = m_connections[i];
        const auto proto = (c.protocol == ConnectionInfo::Protocol::TCP) ? QStringLiteral("TCP")
                                                                         : QStringLiteral("UDP");
        // proto is our own literal; the OS-derived address/state fields are HTML-escaped
        // (consistent with processName) so a malformed value cannot inject markup.
        html += QStringLiteral(
                    "<tr><td>%1</td><td>%2:%3</td><td>%4:%5</td>"
                    "<td>%6</td><td>%7</td></tr>\n")
                    .arg(proto, c.localAddress.toHtmlEscaped())
                    .arg(c.localPort)
                    .arg(c.remoteAddress.toHtmlEscaped())
                    .arg(c.remotePort)
                    .arg(c.state.toHtmlEscaped(), c.processName.toHtmlEscaped());
    }
    html += QStringLiteral("</table>\n");

    if (m_connections.size() > limit) {
        html += QStringLiteral("<p class=\"meta\">... and %1 more connections</p>\n")
                    .arg(m_connections.size() - limit);
    }

    return html;
}

QString NetworkDiagnosticReportGenerator::buildShareSection() const {
    QString html;
    html += QStringLiteral("<h2>Network Shares</h2>\n");
    html += QStringLiteral(
        "<table>\n<tr><th>UNC Path</th><th>Type</th>"
        "<th>Read</th><th>Write</th><th>Remark</th></tr>\n");

    for (const auto& s : m_shares) {
        auto typeStr = QStringLiteral("Disk");
        switch (s.type) {
        case NetworkShareInfo::ShareType::Printer:
            typeStr = QStringLiteral("Printer");
            break;
        case NetworkShareInfo::ShareType::Device:
            typeStr = QStringLiteral("Device");
            break;
        case NetworkShareInfo::ShareType::IPC:
            typeStr = QStringLiteral("IPC");
            break;
        case NetworkShareInfo::ShareType::Special:
            typeStr = QStringLiteral("Special");
            break;
        default:
            break;
        }

        const auto readIcon = s.canRead ? QStringLiteral("[x]") : QStringLiteral("[ ]");
        const auto writeIcon = s.canWrite ? QStringLiteral("[x]") : QStringLiteral("[ ]");
        const auto readClass = s.canRead ? QStringLiteral("success") : QStringLiteral("error");
        const auto writeClass = s.canWrite ? QStringLiteral("success") : QStringLiteral("error");

        html += QStringLiteral(
                    "<tr><td>%1</td><td>%2</td>"
                    "<td class=\"%3\">%4</td><td class=\"%5\">%6</td>"
                    "<td>%7</td></tr>\n")
                    .arg(s.uncPath.toHtmlEscaped(),
                         typeStr,
                         readClass,
                         readIcon,
                         writeClass,
                         writeIcon,
                         s.remark.toHtmlEscaped());
    }
    html += QStringLiteral("</table>\n");
    return html;
}

QString NetworkDiagnosticReportGenerator::buildNotRunSection(const QString& title) const {
    // Render an explicit marker for a diagnostic that was attempted but returned no data
    // (it failed or produced nothing), rather than silently omitting the section. No data
    // is fabricated -- only the not-run state is stated.
    return QStringLiteral(
               "<h2>%1</h2>\n"
               "<p class=\"warning\">This diagnostic was run but returned no "
               "results (it failed or produced no data).</p>\n")
        .arg(title.toHtmlEscaped());
}

QString NetworkDiagnosticReportGenerator::buildHtmlFooter() const {
    return QStringLiteral(
        "<hr>\n"
        "<p class=\"meta\">Generated by S.A.K. Utility -- "
        "Network Diagnostics & Troubleshooting</p>\n"
        "</body>\n</html>\n");
}

void NetworkDiagnosticReportGenerator::populateRootJson(QJsonObject& root) const {
    // root is built up by this function, so a non-empty precondition is inverted and always fires;
    // an empty m_sections (metadata-only report) is a legitimate, test-covered case.
    root[QStringLiteral("reportType")] = QStringLiteral("NetworkDiagnostic");
    root[QStringLiteral("generated")] = QDateTime::currentDateTime().toString(Qt::ISODate);
    root[QStringLiteral("technician")] = m_technicianName;
    root[QStringLiteral("ticket")] = m_ticketNumber;
    root[QStringLiteral("notes")] = m_notes;

    appendJsonSections(root);
}

void NetworkDiagnosticReportGenerator::appendHtmlSections(QString& html) const {
    using Builder = QString (NetworkDiagnosticReportGenerator::*)() const;
    struct SectionBuilder {
        Section section{};
        Builder builder{};
        const char* name{};
    };
    static const auto kBuilders = std::to_array<SectionBuilder>({
        {
            .section = Section::AdapterConfig,
            .builder = &NetworkDiagnosticReportGenerator::buildAdapterSection,
            .name = "Network Adapters",
        },
        {
            .section = Section::PingResults,
            .builder = &NetworkDiagnosticReportGenerator::buildPingSection,
            .name = "Ping Results",
        },
        {
            .section = Section::TracerouteResults,
            .builder = &NetworkDiagnosticReportGenerator::buildTracerouteSection,
            .name = "Traceroute",
        },
        {
            .section = Section::DnsResults,
            .builder = &NetworkDiagnosticReportGenerator::buildDnsSection,
            .name = "DNS Query Results",
        },
        {
            .section = Section::PortScanResults,
            .builder = &NetworkDiagnosticReportGenerator::buildPortScanSection,
            .name = "Port Scan Results",
        },
        {
            .section = Section::BandwidthResults,
            .builder = &NetworkDiagnosticReportGenerator::buildBandwidthSection,
            .name = "Bandwidth Test Results",
        },
        {
            .section = Section::WiFiAnalysis,
            .builder = &NetworkDiagnosticReportGenerator::buildWiFiSection,
            .name = "Wi-Fi Analysis",
        },
        {
            .section = Section::FirewallAudit,
            .builder = &NetworkDiagnosticReportGenerator::buildFirewallSection,
            .name = "Firewall Audit",
        },
        {
            .section = Section::ActiveConnections,
            .builder = &NetworkDiagnosticReportGenerator::buildConnectionSection,
            .name = "Active Connections",
        },
        {
            .section = Section::NetworkShares,
            .builder = &NetworkDiagnosticReportGenerator::buildShareSection,
            .name = "Network Shares",
        },
    });

    for (const auto& entry : kBuilders) {
        if (m_sections.contains(entry.section)) {
            html += (this->*entry.builder)();
        } else if (m_notRunSections.contains(entry.section)) {
            html += buildNotRunSection(QString::fromLatin1(entry.name));
        }
    }
}

void NetworkDiagnosticReportGenerator::appendJsonSections(QJsonObject& root) const {
    // The `root` parameter name is load-bearing, not decoration: without it cppcheck parses
    // `(QJsonObject&)` as a C-style cast to a reference and reports cstyleCast here. Deleting
    // it -- as a "drop unused parameter names" tidy-up would -- silently re-breaks the gate.
    using Appender = void (NetworkDiagnosticReportGenerator::*)(QJsonObject& root) const;
    using Self = NetworkDiagnosticReportGenerator;
    static constexpr auto kAppenders = std::to_array<std::tuple<Section, Appender, const char*>>({
        {Section::AdapterConfig, &Self::appendAdapterConfigJson, "Network Adapters"},
        {Section::PingResults, &Self::appendPingResultsJson, "Ping Results"},
        {Section::TracerouteResults, &Self::appendTracerouteResultsJson, "Traceroute"},
        {Section::DnsResults, &Self::appendDnsResultsJson, "DNS Query Results"},
        {Section::PortScanResults, &Self::appendPortScanResultsJson, "Port Scan Results"},
        {Section::BandwidthResults, &Self::appendBandwidthResultsJson, "Bandwidth Test Results"},
        {Section::WiFiAnalysis, &Self::appendWiFiAnalysisJson, "Wi-Fi Analysis"},
        {Section::FirewallAudit, &Self::appendFirewallAuditJson, "Firewall Audit"},
        {Section::ActiveConnections, &Self::appendActiveConnectionsJson, "Active Connections"},
        {Section::NetworkShares, &Self::appendNetworkSharesJson, "Network Shares"},
    });

    QJsonArray notRun;
    for (const auto& [section, appender, name] : kAppenders) {
        if (m_sections.contains(section)) {
            (this->*appender)(root);
        } else if (m_notRunSections.contains(section)) {
            notRun.append(QString::fromLatin1(name));
        }
    }
    if (!notRun.isEmpty()) {
        root[QStringLiteral("sectionsNotRun")] = notRun;
    }
}

void NetworkDiagnosticReportGenerator::appendAdapterConfigJson(QJsonObject& root) const {
    // populateRootJson() writes five metadata keys before dispatching through
    // appendJsonSections(), the only path that reaches this appender.
    Q_ASSERT(!root.isEmpty());
    QJsonArray adapters;
    for (const auto& a : m_adapters) {
        QJsonObject obj;
        obj[QStringLiteral("name")] = a.name;
        obj[QStringLiteral("type")] = a.adapterType;
        obj[QStringLiteral("mac")] = a.macAddress;
        obj[QStringLiteral("connected")] = a.isConnected;
        obj[QStringLiteral("speedBps")] = static_cast<qint64>(a.linkSpeedBps);

        QJsonArray ips;
        for (const auto& ip : a.ipv4Addresses) {
            ips.append(ip);
        }
        obj[QStringLiteral("ipv4")] = ips;
        adapters.append(obj);
    }
    root[QStringLiteral("adapters")] = adapters;
}

void NetworkDiagnosticReportGenerator::appendPingResultsJson(QJsonObject& root) const {
    QJsonObject ping;
    ping[QStringLiteral("target")] = m_pingResult.target;
    ping[QStringLiteral("sent")] = m_pingResult.sent;
    ping[QStringLiteral("received")] = m_pingResult.received;
    ping[QStringLiteral("lossPercent")] = m_pingResult.lossPercent;
    ping[QStringLiteral("minRtt")] = m_pingResult.minRtt;
    ping[QStringLiteral("maxRtt")] = m_pingResult.maxRtt;
    ping[QStringLiteral("avgRtt")] = m_pingResult.avgRtt;
    ping[QStringLiteral("jitter")] = m_pingResult.jitter;
    root[QStringLiteral("ping")] = ping;
}

void NetworkDiagnosticReportGenerator::appendTracerouteResultsJson(QJsonObject& root) const {
    // populateRootJson() writes five metadata keys before dispatching through
    // appendJsonSections(), the only path that reaches this appender.
    Q_ASSERT(!root.isEmpty());
    QJsonObject trace;
    trace[QStringLiteral("target")] = m_tracerouteResult.target;
    trace[QStringLiteral("reached")] = m_tracerouteResult.reachedTarget;

    QJsonArray hops;
    for (const auto& h : m_tracerouteResult.hops) {
        QJsonObject hop;
        hop[QStringLiteral("hop")] = h.hopNumber;
        hop[QStringLiteral("ip")] = h.ipAddress;
        hop[QStringLiteral("hostname")] = h.hostname;
        hop[QStringLiteral("avgRtt")] = h.avgRttMs;
        hop[QStringLiteral("timedOut")] = h.timedOut;
        hops.append(hop);
    }
    trace[QStringLiteral("hops")] = hops;
    root[QStringLiteral("traceroute")] = trace;
}

void NetworkDiagnosticReportGenerator::appendDnsResultsJson(QJsonObject& root) const {
    // populateRootJson() writes five metadata keys before dispatching through
    // appendJsonSections(), the only path that reaches this appender.
    Q_ASSERT(!root.isEmpty());
    QJsonArray dnsArr;
    for (const auto& r : m_dnsResults) {
        QJsonObject obj;
        obj[QStringLiteral("query")] = r.queryName;
        obj[QStringLiteral("type")] = r.recordType;
        obj[QStringLiteral("server")] = r.dnsServer;
        obj[QStringLiteral("success")] = r.success;
        obj[QStringLiteral("responseMs")] = r.responseTimeMs;

        QJsonArray answers;
        for (const auto& a : r.answers) {
            answers.append(a);
        }
        obj[QStringLiteral("answers")] = answers;
        dnsArr.append(obj);
    }
    root[QStringLiteral("dns")] = dnsArr;
}

void NetworkDiagnosticReportGenerator::appendPortScanResultsJson(QJsonObject& root) const {
    // populateRootJson() writes five metadata keys before dispatching through
    // appendJsonSections(), the only path that reaches this appender.
    Q_ASSERT(!root.isEmpty());
    QJsonArray portArr;
    for (const auto& r : m_portScanResults) {
        QJsonObject obj;
        obj[QStringLiteral("port")] = r.port;
        obj[QStringLiteral("state")] =
            (r.state == PortScanResult::State::Open)       ? QStringLiteral("open")
            : (r.state == PortScanResult::State::Closed)   ? QStringLiteral("closed")
            : (r.state == PortScanResult::State::Filtered) ? QStringLiteral("filtered")
                                                           : QStringLiteral("error");
        obj[QStringLiteral("service")] = r.serviceName;
        obj[QStringLiteral("responseMs")] = r.responseTimeMs;
        portArr.append(obj);
    }
    root[QStringLiteral("portScan")] = portArr;
}

void NetworkDiagnosticReportGenerator::appendBandwidthResultsJson(QJsonObject& root) const {
    QJsonObject bw;
    bw[QStringLiteral("target")] = m_bandwidthResult.target;
    bw[QStringLiteral("downloadMbps")] = m_bandwidthResult.downloadMbps;
    bw[QStringLiteral("uploadMbps")] = m_bandwidthResult.uploadMbps;
    if (m_bandwidthResult.mode == BandwidthTestResult::TestMode::LanIperf3) {
        bw[QStringLiteral("mode")] = QStringLiteral("lan-iperf3");
        bw[QStringLiteral("jitterMs")] = m_bandwidthResult.jitterMs;
        bw[QStringLiteral("packetLoss")] = m_bandwidthResult.packetLossPercent;
    } else {
        bw[QStringLiteral("mode")] = QStringLiteral("wan-http");
        // Null, not a number, when the probe could not measure a latency.
        bw[QStringLiteral("latencyMs")] = m_bandwidthResult.latencyMs < 0.0
                                              ? QJsonValue()
                                              : QJsonValue(m_bandwidthResult.latencyMs);
    }
    root[QStringLiteral("bandwidth")] = bw;
}

void NetworkDiagnosticReportGenerator::appendWiFiAnalysisJson(QJsonObject& root) const {
    QJsonArray wifiArr;
    for (const auto& n : m_wifiNetworks) {
        QJsonObject obj;
        obj[QStringLiteral("ssid")] = n.ssid;
        obj[QStringLiteral("bssid")] = n.bssid;
        obj[QStringLiteral("rssi")] = n.rssiDbm;
        obj[QStringLiteral("channel")] = n.channelNumber;
        obj[QStringLiteral("band")] = n.band;
        obj[QStringLiteral("security")] = n.authentication;
        obj[QStringLiteral("vendor")] = n.apVendor;
        wifiArr.append(obj);
    }
    root[QStringLiteral("wifi")] = wifiArr;
}

void NetworkDiagnosticReportGenerator::appendFirewallAuditJson(QJsonObject& root) const {
    QJsonObject fw;
    fw[QStringLiteral("totalRules")] = m_firewallRules.size();
    fw[QStringLiteral("conflicts")] = m_firewallConflicts.size();
    fw[QStringLiteral("gaps")] = m_firewallGaps.size();
    root[QStringLiteral("firewall")] = fw;
}

void NetworkDiagnosticReportGenerator::appendActiveConnectionsJson(QJsonObject& root) const {
    QJsonObject conn;
    conn[QStringLiteral("total")] = m_connections.size();
    root[QStringLiteral("connections")] = conn;
}

void NetworkDiagnosticReportGenerator::appendNetworkSharesJson(QJsonObject& root) const {
    QJsonArray shareArr;
    for (const auto& s : m_shares) {
        QJsonObject obj;
        obj[QStringLiteral("path")] = s.uncPath;
        obj[QStringLiteral("canRead")] = s.canRead;
        obj[QStringLiteral("canWrite")] = s.canWrite;
        shareArr.append(obj);
    }
    root[QStringLiteral("shares")] = shareArr;
}

QString NetworkDiagnosticReportGenerator::toJson() const {
    QJsonObject root;
    populateRootJson(root);

    const QJsonDocument doc(root);
    return QString::fromUtf8(doc.toJson(QJsonDocument::Indented));
}

}  // namespace sak
