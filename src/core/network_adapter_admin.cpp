// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file network_adapter_admin.cpp
/// @brief Every network-adapter mutation, through a System32-qualified netsh (or ipconfig).

#include "sak/network_adapter_admin.h"

#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/network_adapter_inspector.h"
#include "sak/process_runner.h"

#include <QDeadlineTimer>
#include <QHostAddress>
#include <QThread>

#include <algorithm>
#include <chrono>

namespace sak {

namespace {

/// The first printable ASCII codepoint. Anything below it is a C0 control character.
constexpr char16_t kFirstPrintableAscii = 0x20;

/// DEL. Not a C0 control, but equally not something that belongs in an adapter name.
constexpr char16_t kDeleteCodepoint = 0x7F;

/// The preference position netsh gives the primary DNS server. Secondaries start after it.
constexpr int kPrimaryDnsIndex = 1;

/// An IPv4 address has exactly four octets. Not three, and not one -- see isDottedIpv4.
constexpr int kIpv4OctetCount = 4;

/// The largest value a single octet can hold, and the most digits one may be written with.
constexpr int kMaxOctetValue = 255;
constexpr int kMaxOctetDigits = 3;

/// One octet of a dotted IPv4 address: 1-3 ASCII digits, value 0-255, and no leading zero unless
/// the octet IS zero. The leading-zero rule is not cosmetic: the C `inet_aton` family reads a
/// leading zero as OCTAL, so "010.1.1.1" means 8.1.1.1 to some parsers and 10.1.1.1 to others.
/// Refusing the ambiguous spelling outright means every consumer of a validated address agrees on
/// what it says.
bool isIpv4Octet(QStringView octet) {
    if (octet.isEmpty() || octet.size() > kMaxOctetDigits) {
        return false;
    }
    // Deliberately ASCII-only: QChar::isDigit() also accepts non-ASCII decimal digits, which
    // QString::toInt would then convert, letting a non-ASCII spelling of an address through.
    if (!std::ranges::all_of(octet, [](const QChar ch) {
            return ch >= QLatin1Char('0') && ch <= QLatin1Char('9');
        })) {
        return false;
    }
    if (octet.size() > 1 && octet.front() == QLatin1Char('0')) {
        return false;
    }
    return octet.toInt() <= kMaxOctetValue;
}

}  // namespace

bool isDottedIpv4(const QString& value) {
    // Hand-parsed rather than delegated to QHostAddress, which accepts the abbreviated inet_aton
    // forms: it reads "192.168.1" as 192.168.0.1 and "8.8.4" as 8.8.0.4. Four files carried a copy
    // of that check, each with a comment claiming it accepted only a complete address, and none of
    // them did. A caller that types or a model that emits a three-part address would have had a
    // DIFFERENT address configured than the one it asked for, silently.
    const QList<QStringView> octets = QStringView{value}.split(QLatin1Char('.'));
    if (octets.size() != kIpv4OctetCount) {
        return false;
    }
    return std::ranges::all_of(octets, isIpv4Octet);
}

bool isValidNewAdapterName(const QString& name) {
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty() || trimmed.size() > kMaxAdapterNameLength) {
        return false;
    }
    // Reject the token shapes netsh's own parser would read as something other than a name, and
    // any control byte (which would also corrupt a log line carrying the name).
    if (trimmed.startsWith(QLatin1Char('-')) || trimmed.startsWith(QLatin1Char('/'))) {
        return false;
    }
    return std::ranges::none_of(trimmed, [](const QChar ch) {
        return ch.unicode() < kFirstPrintableAscii || ch.unicode() == kDeleteCodepoint ||
               ch == QLatin1Char('=') || ch == QLatin1Char('"');
    });
}

QString resolveAdapterName(const QStringList& available, const QString& requested) {
    const QString wanted = requested.trimmed();
    if (wanted.isEmpty()) {
        return {};
    }
    const auto found = std::ranges::find_if(available, [&](const QString& name) {
        return name.compare(wanted, Qt::CaseInsensitive) == 0;
    });
    return found == available.cend() ? QString{} : *found;
}

QStringList adapterAdminStateArgs(const QString& adapter_name, bool enabled) {
    return {
        QStringLiteral("interface"),
        QStringLiteral("set"),
        QStringLiteral("interface"),
        adapter_name,
        enabled ? QStringLiteral("admin=ENABLED") : QStringLiteral("admin=DISABLED"),
    };
}

QStringList adapterRenameArgs(const QString& adapter_name, const QString& new_name) {
    return {
        QStringLiteral("interface"),
        QStringLiteral("set"),
        QStringLiteral("interface"),
        adapter_name,
        QStringLiteral("newname=") + new_name,
    };
}

namespace {

/// The text netsh printed, preferring stderr and falling back to stdout.
QString netshDetail(const ProcessResult& result) {
    const QString err = result.std_err.trimmed();
    return err.isEmpty() ? result.std_out.trimmed() : err;
}

/// True when a completed netsh run should be treated as a failure.
///
/// netsh is not dependable about exit codes: it prints an error and can still exit 0. Before these
/// paths were unified this tree carried BOTH rules -- EthernetConfigManager treated a run as failed
/// on `!succeeded() || output contains "error"`, while the diagnostic panel looked at the exit code
/// alone -- so the same netsh outcome was classified two different ways depending on which button
/// the technician pressed. This is the union, i.e. the stricter of the two: adopting it means an
/// operation netsh reports an error for is no longer shown as success anywhere.
///
/// The text half is deliberately a supplement to the exit code, never a substitute for it. netsh
/// localizes its messages, so on a non-English Windows only the exit code will fire -- which is
/// exactly why the exit code is checked first and unconditionally.
bool netshReportedFailure(const ProcessResult& result) {
    if (!result.succeeded()) {
        return true;
    }
    return netshDetail(result).contains(QStringLiteral("error"), Qt::CaseInsensitive);
}

/// Run one netsh command. System32-qualified, never the bare name: CreateProcess searches the
/// current directory ahead of System32, and these commands are privileged, so an unresolvable path
/// is a FAILED operation rather than a PATH-found binary.
AdapterAdminOutcome runAdapterNetsh(const QStringList& args, const QString& success_message) {
    const QString netsh_exe = sak::system32Path(QStringLiteral("netsh.exe"));
    if (netsh_exe.isEmpty()) {
        sak::logError("Cannot resolve the System32 netsh.exe path; adapter administration aborted");
        return {
            .succeeded = false,
            .message = QStringLiteral(
                "Cannot resolve the System32 netsh.exe path; refusing to run a "
                "privileged adapter command from an unverified location"),
        };
    }

    const ProcessResult result = sak::runProcess(netsh_exe, args, sak::kTimerNetshWaitMs);
    if (result.timed_out) {
        return {
            .succeeded = false,
            .message = QStringLiteral("The netsh adapter command timed out"),
        };
    }
    if (netshReportedFailure(result)) {
        const QString detail = netshDetail(result);
        return {
            .succeeded = false,
            .message = QStringLiteral(
                           "netsh refused the adapter command (changing adapter state needs "
                           "administrator rights; run S.A.K. elevated)%1")
                           .arg(detail.isEmpty() ? QString() : QStringLiteral(": ") + detail),
        };
    }
    return {.succeeded = true, .message = success_message};
}

/// Run one ipconfig lease command. Same System32 anti-hijack rule as netsh.
AdapterAdminOutcome runLeaseIpconfig(const QStringList& args,
                                     int timeout_ms,
                                     const QString& success_message,
                                     const QString& failure_prefix) {
    const QString ipconfig_exe = sak::system32Path(QStringLiteral("ipconfig.exe"));
    if (ipconfig_exe.isEmpty()) {
        sak::logError("Cannot resolve the System32 ipconfig.exe path; DHCP lease command aborted");
        return {
            .succeeded = false,
            .message = QStringLiteral(
                "Cannot resolve the System32 ipconfig.exe path; refusing to run a "
                "lease command from an unverified location"),
        };
    }
    const ProcessResult result = sak::runProcess(ipconfig_exe, args, timeout_ms);
    if (result.timed_out) {
        return {
            .succeeded = false,
            .message = QStringLiteral("The ipconfig lease command timed out"),
        };
    }
    if (!result.succeeded()) {
        const QString detail = netshDetail(result);
        return {
            .succeeded = false,
            .message = failure_prefix +
                       (detail.isEmpty() ? QString() : QStringLiteral(": ") + detail),
        };
    }
    return {.succeeded = true, .message = success_message};
}

}  // namespace

QString staticIpv4ConfigurationProblem(const QString& address,
                                       const QString& mask,
                                       const QString& gateway) {
    // Each field names ITSELF in the refusal. A single generic message would leave an operator
    // guessing which of three fields to correct.
    if (!isDottedIpv4(address)) {
        return QStringLiteral("'%1' is not a valid IPv4 address").arg(address);
    }
    if (!isDottedIpv4(mask)) {
        return QStringLiteral("'%1' is not a valid dotted IPv4 subnet mask").arg(mask);
    }
    if (!gateway.isEmpty() && !isDottedIpv4(gateway)) {
        return QStringLiteral("'%1' is not a valid IPv4 gateway address").arg(gateway);
    }
    return {};
}

QString staticDnsProblem(const QStringList& servers) {
    if (servers.isEmpty()) {
        return QStringLiteral("No DNS servers were supplied");
    }
    // The WHOLE list is checked before anything is applied. Validating lazily would let a bad
    // third entry stop the sequence after the primary had already replaced the adapter's resolver.
    const auto invalid =
        std::ranges::find_if(servers, [](const QString& server) { return !isDottedIpv4(server); });
    return invalid == servers.cend()
               ? QString{}
               : QStringLiteral("'%1' is not a valid IPv4 DNS server address").arg(*invalid);
}

AdapterAdminOutcome setAdapterEnabled(const QString& adapter_name, bool enabled) {
    if (adapter_name.trimmed().isEmpty()) {
        return {.succeeded = false, .message = QStringLiteral("No adapter name was supplied")};
    }
    return runAdapterNetsh(adapterAdminStateArgs(adapter_name, enabled),
                           enabled ? QStringLiteral("Enabled adapter '%1'").arg(adapter_name)
                                   : QStringLiteral("Disabled adapter '%1'").arg(adapter_name));
}

AdapterAdminOutcome renameAdapter(const QString& adapter_name, const QString& new_name) {
    if (adapter_name.trimmed().isEmpty()) {
        return {.succeeded = false, .message = QStringLiteral("No adapter name was supplied")};
    }
    // Validate BEFORE building the argument vector, so a rejected name never reaches netsh at
    // all rather than being handed over and refused there.
    if (!isValidNewAdapterName(new_name)) {
        return {
            .succeeded = false,
            .message = QStringLiteral(
                           "'%1' is not a usable adapter name: it must be 1-%2 characters, "
                           "must not contain '=', a double quote or a control character, and "
                           "must not begin with '-' or '/'")
                           .arg(new_name)
                           .arg(kMaxAdapterNameLength),
        };
    }
    const QString trimmed_new_name = new_name.trimmed();
    if (trimmed_new_name.compare(adapter_name, Qt::CaseInsensitive) == 0) {
        return {
            .succeeded = false,
            .message = QStringLiteral("Adapter '%1' already has that name").arg(adapter_name),
        };
    }
    return runAdapterNetsh(
        adapterRenameArgs(adapter_name, trimmed_new_name),
        QStringLiteral("Renamed adapter '%1' to '%2'").arg(adapter_name, trimmed_new_name));
}

// ---------------------------------------------------------------------------
// IPv4 configuration
// ---------------------------------------------------------------------------

QStringList adapterStaticIpv4Args(const QString& adapter_name,
                                  const QString& address,
                                  const QString& mask) {
    return {
        QStringLiteral("interface"),
        QStringLiteral("ipv4"),
        QStringLiteral("set"),
        QStringLiteral("address"),
        QStringLiteral("name=") + adapter_name,
        QStringLiteral("source=static"),
        QStringLiteral("address=") + address,
        QStringLiteral("mask=") + mask,
        QStringLiteral("gateway=none"),
    };
}

QStringList adapterDhcpAddressArgs(const QString& adapter_name) {
    return {
        QStringLiteral("interface"),
        QStringLiteral("ipv4"),
        QStringLiteral("set"),
        QStringLiteral("address"),
        QStringLiteral("name=") + adapter_name,
        QStringLiteral("source=dhcp"),
    };
}

QStringList adapterDhcpDnsArgs(const QString& adapter_name) {
    return {
        QStringLiteral("interface"),
        QStringLiteral("ipv4"),
        QStringLiteral("set"),
        QStringLiteral("dnsservers"),
        QStringLiteral("name=") + adapter_name,
        QStringLiteral("source=dhcp"),
    };
}

QStringList adapterStaticPrimaryDnsArgs(const QString& adapter_name,
                                        const QString& address,
                                        DnsRegistration registration) {
    QStringList args = {
        QStringLiteral("interface"),
        QStringLiteral("ipv4"),
        QStringLiteral("set"),
        QStringLiteral("dnsservers"),
        QStringLiteral("name=") + adapter_name,
        QStringLiteral("source=static"),
        QStringLiteral("address=") + address,
    };
    if (registration == DnsRegistration::PrimarySuffixOnly) {
        args << QStringLiteral("register=primary");
    }
    return args;
}

QStringList adapterAdditionalDnsArgs(const QString& adapter_name,
                                     const QString& address,
                                     int index) {
    return {
        QStringLiteral("interface"),
        QStringLiteral("ipv4"),
        QStringLiteral("add"),
        QStringLiteral("dnsservers"),
        QStringLiteral("name=") + adapter_name,
        QStringLiteral("address=") + address,
        QStringLiteral("index=") + QString::number(index),
    };
}

AdapterAdminOutcome setAdapterStaticIpv4(const QString& adapter_name,
                                         const QString& address,
                                         const QString& mask,
                                         const QString& gateway,
                                         AdapterIpv4Dialect dialect) {
    // The dialect differs only in DNS registration now; the address and gateway are set one way.
    static_cast<void>(dialect);
    if (adapter_name.trimmed().isEmpty()) {
        return {.succeeded = false, .message = QStringLiteral("No adapter name was supplied")};
    }
    const QString problem = staticIpv4ConfigurationProblem(address, mask, gateway);
    if (!problem.isEmpty()) {
        return {.succeeded = false, .message = problem};
    }
    AdapterAdminOutcome set_address = runAdapterNetsh(
        adapterStaticIpv4Args(adapter_name, address, mask),
        QStringLiteral("Set a static IPv4 configuration on '%1'").arg(adapter_name));
    if (!set_address.succeeded || gateway.isEmpty()) {
        return set_address;
    }
    AdapterAdminOutcome add_gateway = runAdapterNetsh(
        adapterDefaultGatewayArgs(IpFamily::V4, adapter_name, gateway, std::nullopt),
        set_address.message);
    if (!add_gateway.succeeded) {
        return {
            .succeeded = false,
            .message = QStringLiteral(
                           "Set the static address on '%1', but its gateway %2 could not be "
                           "added. %3")
                           .arg(adapter_name, gateway, add_gateway.message),
        };
    }
    return add_gateway;
}

namespace {

/// What the adapter reads back as, for the end of a static setup's message.
QString readBackText(const NetworkAdapterInfo& adapter) {
    const auto listed = [](const QVector<QString>& values) {
        return values.isEmpty() ? QStringLiteral("none")
                                : QStringList(values.cbegin(), values.cend()).join(", ");
    };
    return QStringLiteral("Address %1, gateway %2, DNS %3")
        .arg(listed(adapter.ipv4Addresses),
             adapter.ipv4Gateway.isEmpty() ? QStringLiteral("none") : adapter.ipv4Gateway,
             listed(adapter.ipv4DnsServers));
}

}  // namespace

AdapterAdminOutcome setAdapterStaticIpv4Setup(const QString& adapter_name,
                                              const StaticIpv4Setup& setup,
                                              AdapterIpv4Dialect dialect,
                                              const AdapterReadback& read_back) {
    AdapterAdminOutcome set =
        setAdapterStaticIpv4(adapter_name, setup.address, setup.mask, setup.gateway, dialect);
    if (!set.succeeded) {
        return set;
    }
    if (!setup.dns_servers.isEmpty()) {
        const DnsApplyOutcome dns =
            setAdapterStaticDns(adapter_name, setup.dns_servers, dialect.dns_registration);
        if (!dns.succeeded) {
            return {
                .succeeded = false,
                .message = QStringLiteral(
                               "Set the static address on '%1', but its DNS servers could not "
                               "be kept. %2")
                               .arg(adapter_name, dns.message),
            };
        }
    }
    const std::optional<NetworkAdapterInfo> now = read_back(adapter_name);
    return {
        .succeeded = true,
        .message = now.has_value()
                       ? QStringLiteral("%1. %2").arg(set.message, readBackText(*now))
                       : set.message + QStringLiteral(" (could not read the adapter back)"),
    };
}

DnsApplyOutcome setAdapterStaticDns(const QString& adapter_name,
                                    const QStringList& servers,
                                    DnsRegistration registration) {
    if (adapter_name.trimmed().isEmpty()) {
        return {
            .succeeded = false,
            .primary_applied = false,
            .message = QStringLiteral("No adapter name was supplied"),
        };
    }
    const QString problem = staticDnsProblem(servers);
    if (!problem.isEmpty()) {
        return {.succeeded = false, .primary_applied = false, .message = problem};
    }

    const AdapterAdminOutcome primary =
        runAdapterNetsh(adapterStaticPrimaryDnsArgs(adapter_name, servers.first(), registration),
                        QStringLiteral("Set DNS servers on '%1'").arg(adapter_name));
    if (!primary.succeeded) {
        return {
            .succeeded = false,
            .primary_applied = false,
            .message = QStringLiteral("Failed to set the primary DNS server on '%1'. %2")
                           .arg(adapter_name, primary.message),
        };
    }

    // The primary is LIVE from here on: the `set dnsservers source=static` above replaced the
    // adapter's ENTIRE DNS list. Every later return therefore reports primary_applied = true, so a
    // failed secondary is surfaced as a partial apply rather than as "nothing happened".
    for (int i = 1; i < servers.size(); ++i) {
        const AdapterAdminOutcome extra = runAdapterNetsh(
            adapterAdditionalDnsArgs(adapter_name, servers.at(i), kPrimaryDnsIndex + i), QString());
        if (!extra.succeeded) {
            return {
                .succeeded = false,
                .primary_applied = true,
                .message = QStringLiteral(
                               "Partially configured DNS on '%1': primary %2 is live, but "
                               "adding %3 failed. %4")
                               .arg(adapter_name, servers.first(), servers.at(i), extra.message),
            };
        }
    }
    return {.succeeded = true, .primary_applied = true, .message = primary.message};
}

namespace {

/// How often the read-back looks for the lease while it waits.
constexpr int kDhcpReadbackPollMs = 500;

/// The first IPv4 address that a DHCP server gave, not a 169.254 self-assigned one.
QString leasedIpv4(const NetworkAdapterInfo& adapter) {
    const auto found = std::ranges::find_if(adapter.ipv4Addresses, [](const auto& a) {
        return !a.startsWith(QStringLiteral("169.254."));
    });
    return found == adapter.ipv4Addresses.cend() ? QString() : *found;
}

/// Waits up to @p wait_ms for @p adapter_name to read back a leased address and a gateway, and
/// records what it read last in @p outcome.
void readBackLease(const QString& adapter_name,
                   const AdapterReadback& read_back,
                   int wait_ms,
                   DhcpApplyOutcome& outcome) {
    const QDeadlineTimer deadline(std::max(wait_ms, 0));
    while (true) {
        if (const auto adapter = read_back(adapter_name); adapter.has_value()) {
            outcome.ipv4_address = leasedIpv4(*adapter);
            outcome.ipv4_gateway = adapter->ipv4Gateway;
            outcome.ipv4_dns = QStringList(adapter->ipv4DnsServers.cbegin(),
                                           adapter->ipv4DnsServers.cend());
            outcome.lease_obtained = !outcome.ipv4_address.isEmpty() &&
                                     !outcome.ipv4_gateway.isEmpty();
        }
        if (outcome.lease_obtained || deadline.hasExpired()) {
            return;
        }
        QThread::sleep(std::chrono::milliseconds(
            std::min<qint64>(kDhcpReadbackPollMs, std::max<qint64>(deadline.remainingTime(), 1))));
    }
}

/// The switch succeeded (its own message says how); add what the lease brought, or that it has not
/// come yet.
QString leaseMessage(const DhcpApplyOutcome& outcome, const AdapterAdminOutcome& renew) {
    const QString& switched = outcome.message;
    if (outcome.lease_obtained) {
        return QStringLiteral("%1. Address %2, gateway %3, DNS %4")
            .arg(switched,
                 outcome.ipv4_address,
                 outcome.ipv4_gateway,
                 outcome.ipv4_dns.isEmpty() ? QStringLiteral("none")
                                            : outcome.ipv4_dns.join(QStringLiteral(", ")));
    }
    const QString why = renew.succeeded ? QString() : QStringLiteral(" (%1)").arg(renew.message);
    if (!outcome.ipv4_address.isEmpty()) {
        return QStringLiteral(
                   "%1. DHCP enabled, waiting for a default gateway: address %2, no gateway yet%3")
            .arg(switched, outcome.ipv4_address, why);
    }
    return QStringLiteral(
               "%1. DHCP enabled, waiting for an address: no lease from a DHCP server yet%2")
        .arg(switched, why);
}

}  // namespace

void completeDhcpSwitch(const QString& adapter_name,
                        DhcpApplyOutcome& outcome,
                        const AdapterReadback& read_back,
                        int lease_wait_ms) {
    // Ask for the lease now rather than when Windows next gets round to it: from a static setup
    // the adapter otherwise had no default gateway until then. A renew that fails (no DHCP server
    // answering) is not a failed switch; the read-back below says what the adapter has.
    const AdapterAdminOutcome renew = renewAdapterDhcpLease(adapter_name);
    readBackLease(adapter_name, read_back, lease_wait_ms, outcome);
    outcome.message = leaseMessage(outcome, renew);
}

DhcpApplyOutcome enableAdapterDhcp(const QString& adapter_name) {
    return enableAdapterDhcp(adapter_name, NetworkAdapterInspector::findAdapter, kDhcpLeaseWaitMs);
}

DhcpApplyOutcome enableAdapterDhcp(const QString& adapter_name,
                                   const AdapterReadback& read_back,
                                   int lease_wait_ms) {
    DhcpApplyOutcome outcome = setAdapterDhcpMode(adapter_name);
    if (outcome.succeeded) {
        completeDhcpSwitch(adapter_name, outcome, read_back, lease_wait_ms);
    }
    return outcome;
}

DhcpApplyOutcome setAdapterDhcpMode(const QString& adapter_name) {
    if (adapter_name.trimmed().isEmpty()) {
        DhcpApplyOutcome refused;
        refused.message = QStringLiteral("No adapter name was supplied");
        return refused;
    }

    const AdapterAdminOutcome address =
        runAdapterNetsh(adapterDhcpAddressArgs(adapter_name),
                        QStringLiteral("Set '%1' to automatic (DHCP)").arg(adapter_name));
    if (!address.succeeded) {
        DhcpApplyOutcome failed;
        failed.message =
            QStringLiteral("Failed to enable DHCP on '%1'. %2").arg(adapter_name, address.message);
        return failed;
    }

    // The DNS-to-automatic step gets its OWN failure rule rather than the shared one. netsh reports
    // the benign "DNS is already automatic" no-op as a NON-ZERO exit with a message that never
    // contains "error", so the shared rule would false-fail a restore that has already reached the
    // target state. Treat it as failed only on a genuine netsh error, or when the command could not
    // run at all (non-success AND no output) -- both of those leave DNS pinned to the previous
    // static servers, which is a real partial result.
    const QString netsh_exe = sak::system32Path(QStringLiteral("netsh.exe"));
    if (netsh_exe.isEmpty()) {
        DhcpApplyOutcome failed;
        failed.message = QStringLiteral(
                             "Set '%1' IPv4 to automatic (DHCP), but the System32 netsh.exe path "
                             "could not be resolved for the DNS step")
                             .arg(adapter_name);
        return failed;
    }
    const ProcessResult dns =
        sak::runProcess(netsh_exe, adapterDhcpDnsArgs(adapter_name), sak::kTimerNetshWaitMs);
    const QString dns_detail = netshDetail(dns);
    const bool dns_failed = dns.timed_out ||
                            dns_detail.contains(QStringLiteral("error"), Qt::CaseInsensitive) ||
                            (!dns.succeeded() && dns_detail.isEmpty());
    if (dns_failed) {
        DhcpApplyOutcome failed;
        failed.message = QStringLiteral(
                             "Set '%1' IPv4 to automatic (DHCP), but DNS could NOT be set to "
                             "automatic -- it is still pinned to the previous servers%2")
                             .arg(adapter_name,
                                  dns_detail.isEmpty() ? QString()
                                                       : QStringLiteral(": ") + dns_detail);
        return failed;
    }
    DhcpApplyOutcome switched;
    switched.succeeded = true;
    switched.dns_switched = true;
    switched.message =
        QStringLiteral("Set '%1' to automatic (DHCP), including DNS").arg(adapter_name);
    return switched;
}

// ---------------------------------------------------------------------------
// Putting settings back after a network reset
// ---------------------------------------------------------------------------

bool isSelfAssignedIpv4(const QString& value) {
    return isDottedIpv4(value) && value.startsWith(QStringLiteral("169.254."));
}

bool isIpv6Literal(const QString& value) {
    // QHostAddress accepts a zone index ("fe80::1%14") and IPv4 text; neither belongs in a netsh
    // address token for an IPv6 command, so both are refused before parsing.
    if (value.isEmpty() || value.contains(QLatin1Char('%')) || value.contains(QLatin1Char('/')) ||
        !value.contains(QLatin1Char(':'))) {
        return false;
    }
    const QHostAddress address(value);
    return address.protocol() == QAbstractSocket::IPv6Protocol;
}

namespace {

QString familyToken(IpFamily family) {
    return family == IpFamily::V4 ? QStringLiteral("ipv4") : QStringLiteral("ipv6");
}

QString defaultRoutePrefix(IpFamily family) {
    return family == IpFamily::V4 ? QStringLiteral("0.0.0.0/0") : QStringLiteral("::/0");
}

}  // namespace

QStringList adapterAdditionalIpv4AddressArgs(const QString& adapter_name,
                                             const QString& address,
                                             const QString& mask) {
    return {
        QStringLiteral("interface"),
        QStringLiteral("ipv4"),
        QStringLiteral("add"),
        QStringLiteral("address"),
        QStringLiteral("name=") + adapter_name,
        QStringLiteral("address=") + address,
        QStringLiteral("mask=") + mask,
    };
}

QStringList adapterIpv6AddressArgs(const QString& adapter_name,
                                   const QString& address_with_prefix) {
    return {
        QStringLiteral("interface"),
        QStringLiteral("ipv6"),
        QStringLiteral("add"),
        QStringLiteral("address"),
        QStringLiteral("interface=") + adapter_name,
        QStringLiteral("address=") + address_with_prefix,
    };
}

QStringList adapterDefaultGatewayArgs(IpFamily family,
                                      const QString& adapter_name,
                                      const QString& next_hop,
                                      std::optional<int> metric) {
    QStringList args = {
        QStringLiteral("interface"),
        familyToken(family),
        QStringLiteral("add"),
        QStringLiteral("route"),
        QStringLiteral("prefix=") + defaultRoutePrefix(family),
        QStringLiteral("interface=") + adapter_name,
        QStringLiteral("nexthop=") + next_hop,
    };
    if (metric.has_value()) {
        args << QStringLiteral("metric=") + QString::number(*metric);
    }
    return args;
}

QStringList adapterFamilyPrimaryDnsArgs(IpFamily family,
                                        const QString& adapter_name,
                                        const QString& address) {
    return {
        QStringLiteral("interface"),
        familyToken(family),
        QStringLiteral("set"),
        QStringLiteral("dnsservers"),
        QStringLiteral("name=") + adapter_name,
        QStringLiteral("source=static"),
        QStringLiteral("address=") + address,
    };
}

QStringList adapterFamilyAdditionalDnsArgs(IpFamily family,
                                           const QString& adapter_name,
                                           const QString& address,
                                           int index) {
    return {
        QStringLiteral("interface"),
        familyToken(family),
        QStringLiteral("add"),
        QStringLiteral("dnsservers"),
        QStringLiteral("name=") + adapter_name,
        QStringLiteral("address=") + address,
        QStringLiteral("index=") + QString::number(index),
    };
}

AdapterAdminOutcome runAdapterCommand(const QStringList& netsh_args,
                                      const QString& success_message) {
    if (netsh_args.isEmpty()) {
        return {.succeeded = false, .message = QStringLiteral("No adapter command was supplied")};
    }
    return runAdapterNetsh(netsh_args, success_message);
}

AdapterAdminOutcome releaseAdapterDhcpLease(const QString& adapter_name) {
    if (adapter_name.trimmed().isEmpty()) {
        return {.succeeded = false, .message = QStringLiteral("No adapter name was supplied")};
    }
    constexpr int kReleaseTimeoutMs = 10'000;
    return runLeaseIpconfig(
        {QStringLiteral("/release"), adapter_name},
        kReleaseTimeoutMs,
        QStringLiteral("Released the DHCP lease on '%1'").arg(adapter_name),
        QStringLiteral("ipconfig could not release the DHCP lease on '%1'").arg(adapter_name));
}

AdapterAdminOutcome renewAdapterDhcpLease(const QString& adapter_name) {
    if (adapter_name.trimmed().isEmpty()) {
        return {.succeeded = false, .message = QStringLiteral("No adapter name was supplied")};
    }
    // A renew waits on a DHCP server round trip, so it gets a longer budget than a release.
    constexpr int kRenewTimeoutMs = 30'000;
    return runLeaseIpconfig(
        {QStringLiteral("/renew"), adapter_name},
        kRenewTimeoutMs,
        QStringLiteral("Renewed the DHCP lease on '%1'").arg(adapter_name),
        QStringLiteral("ipconfig could not renew the DHCP lease on '%1'").arg(adapter_name));
}

}  // namespace sak
