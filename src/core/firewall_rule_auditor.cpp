// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file firewall_rule_auditor.cpp
/// @brief Windows Firewall rule enumeration with conflict/gap analysis via COM

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "sak/firewall_rule_auditor.h"

#include "sak/format_utils.h"
#include "sak/layout_constants.h"

#include <QSet>

#include <algorithm>
#include <bitset>
#include <functional>
#include <limits>
#include <optional>

#include <winsock2.h>

#include <windows.h>

#include <comdef.h>
#include <netfw.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

namespace sak {

namespace {
constexpr int kMaxPortValue = 65'535;
// A real Windows firewall LocalPorts/RemotePorts lists a handful of ports/ranges. An
// expression with more comma-separated tokens than this is pathological; the port helpers
// fail SAFE (assume overlap/coverage) past the cap instead of expanding it, so a hostile
// rule cannot amplify the O(n^2) rule-pair scan into a CPU/memory exhaustion.
constexpr int kMaxPortTokens = 256;
constexpr LONG kProtocolTcp = 6;
constexpr LONG kProtocolUdp = 17;
constexpr LONG kProtocolIcmpV6 = 58;
constexpr LONG kProtocolAny = 256;  // Windows firewall "Any" protocol sentinel
constexpr int kPortRangePartCount = 2;
constexpr int kHResultHexWidth = 8;
constexpr uint16_t kRdpPort = 3389;
constexpr uint16_t kSmbPort = 445;
constexpr int kWildcardRuleWarningThreshold = 5;
constexpr int kDisabledBlockRuleWarningThreshold = 10;

QString firewallRulesCount(qint64 count) {
    return countOf(count, QStringLiteral("firewall rule"), QStringLiteral("firewall rules"));
}

/// @brief RAII wrapper for COM initialization
struct ComInitializer {
    HRESULT hr;
    ComInitializer() : hr(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComInitializer() {
        if (SUCCEEDED(hr)) {
            CoUninitialize();
        }
    }
    [[nodiscard]] bool ok() const { return SUCCEEDED(hr); }
};

/// @brief Convert BSTR to QString safely
[[nodiscard]] QString bstrToQString(BSTR bstr) {
    if (bstr == nullptr) {
        return {};
    }
    // SysStringLen returns an unsigned UINT; a length above INT_MAX would wrap to a negative
    // value in the int that QString::fromWCharArray takes. Clamp fail-closed so a pathological
    // BSTR truncates to a valid length rather than being read with a negative size.
    const UINT len = SysStringLen(bstr);
    const int safe_len = len > static_cast<UINT>(std::numeric_limits<int>::max())
                             ? std::numeric_limits<int>::max()
                             : static_cast<int>(len);
    return QString::fromWCharArray(bstr, safe_len);
}

template <typename T>
struct ComPtr {
    T* ptr = nullptr;
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& other) noexcept : ptr(other.ptr) { other.ptr = nullptr; }
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            reset();
            ptr = other.ptr;
            other.ptr = nullptr;
        }
        return *this;
    }

    void reset(T* new_ptr = nullptr) {
        if (ptr != nullptr) {
            ptr->Release();
        }
        ptr = new_ptr;
    }

    [[nodiscard]] T* get() const { return ptr; }
    [[nodiscard]] T** put() {
        reset();
        return &ptr;
    }

    [[nodiscard]] explicit operator bool() const { return ptr != nullptr; }
    [[nodiscard]] T* operator->() const { return ptr; }
};

struct VariantHolder {
    VARIANT var;
    VariantHolder() { VariantInit(&var); }
    ~VariantHolder() { VariantClear(&var); }
    void reset() {
        VariantClear(&var);
        VariantInit(&var);
    }
};

void populateRuleIdentity(INetFwRule* p_rule, FirewallRule& rule) {
    // Name and description identify the rule in conflict/gap reports. A failed getter leaves
    // them blank, which would present the rule as unnamed fact, so flag the rule incomplete
    // like every other populate helper (B9-10) rather than silently trusting the blank.
    BSTR name = nullptr;
    if (SUCCEEDED(p_rule->get_Name(&name))) {
        rule.name = bstrToQString(name);
        SysFreeString(name);
    } else {
        rule.complete = false;
    }

    BSTR desc = nullptr;
    if (SUCCEEDED(p_rule->get_Description(&desc))) {
        rule.description = bstrToQString(desc);
        SysFreeString(desc);
    } else {
        rule.complete = false;
    }
}

FirewallRule::Protocol protocolFromNumber(LONG proto) {
    switch (proto) {
    case kProtocolTcp:
        return FirewallRule::Protocol::TCP;
    case kProtocolUdp:
        return FirewallRule::Protocol::UDP;
    case 1:
        return FirewallRule::Protocol::ICMPv4;
    case kProtocolIcmpV6:
        return FirewallRule::Protocol::ICMPv6;
    case kProtocolAny:
        return FirewallRule::Protocol::Any;
    default:
        // A specific but unmodeled protocol (e.g. GRE=47) is NOT "Any"; mapping it to Any made a
        // GRE rule falsely overlap every TCP/UDP rule, producing phantom conflicts.
        return FirewallRule::Protocol::Other;
    }
}

void populateRuleDirectionActionAndProtocol(INetFwRule* p_rule, FirewallRule& rule) {
    // tryExtractFirewallRuleFromVariant is the only caller and returns before this
    // when QueryInterface fails or yields a null INetFwRule.
    Q_ASSERT(p_rule);
    // Any getter that fails leaves a DEFAULT (Allow/Inbound/Any) that would
    // misrepresent the rule's posture in a security audit, so flag the rule as
    // incomplete rather than silently trusting the default (B9-10).
    VARIANT_BOOL enabled = VARIANT_FALSE;
    if (SUCCEEDED(p_rule->get_Enabled(&enabled))) {
        // Fail SAFE for a security audit: treat any non-FALSE VARIANT_BOOL as enabled, so a
        // noncanonical TRUE (anything other than VARIANT_TRUE == -1) is still analyzed rather
        // than silently coerced to disabled -- which would hide an active rule from the
        // conflict/gap checks that skip disabled rules.
        rule.enabled = (enabled != VARIANT_FALSE);
    } else {
        rule.complete = false;
    }

    NET_FW_RULE_DIRECTION dir = NET_FW_RULE_DIR_IN;
    if (SUCCEEDED(p_rule->get_Direction(&dir))) {
        rule.direction = (dir == NET_FW_RULE_DIR_IN) ? FirewallRule::Direction::Inbound
                                                     : FirewallRule::Direction::Outbound;
    } else {
        rule.complete = false;
    }

    NET_FW_ACTION action = NET_FW_ACTION_ALLOW;
    if (SUCCEEDED(p_rule->get_Action(&action))) {
        rule.action = (action == NET_FW_ACTION_ALLOW) ? FirewallRule::Action::Allow
                                                      : FirewallRule::Action::Block;
    } else {
        rule.complete = false;
    }

    LONG proto = 0;
    if (SUCCEEDED(p_rule->get_Protocol(&proto))) {
        rule.protocol = protocolFromNumber(proto);
    } else {
        rule.complete = false;
    }
}

void populateRulePortsAndAddresses(INetFwRule* p_rule, FirewallRule& rule) {
    // Same guarantor as populateRuleDirectionActionAndProtocol: the sole caller
    // rejects a null INetFwRule first.
    Q_ASSERT(p_rule);
    // Ports and addresses define the rule's scope; a failed getter leaves it
    // empty, which the conflict/gap logic would read as a different scope, so a
    // failure flags the rule incomplete (B9-10).
    BSTR local_ports = nullptr;
    if (SUCCEEDED(p_rule->get_LocalPorts(&local_ports))) {
        rule.localPorts = bstrToQString(local_ports);
        SysFreeString(local_ports);
    } else {
        rule.complete = false;
    }

    BSTR remote_ports = nullptr;
    if (SUCCEEDED(p_rule->get_RemotePorts(&remote_ports))) {
        rule.remotePorts = bstrToQString(remote_ports);
        SysFreeString(remote_ports);
    } else {
        rule.complete = false;
    }

    BSTR local_addrs = nullptr;
    if (SUCCEEDED(p_rule->get_LocalAddresses(&local_addrs))) {
        rule.localAddresses = bstrToQString(local_addrs);
        SysFreeString(local_addrs);
    } else {
        rule.complete = false;
    }

    BSTR remote_addrs = nullptr;
    if (SUCCEEDED(p_rule->get_RemoteAddresses(&remote_addrs))) {
        rule.remoteAddresses = bstrToQString(remote_addrs);
        SysFreeString(remote_addrs);
    } else {
        rule.complete = false;
    }
}

void populateRuleAppAndProfileInfo(INetFwRule* p_rule, FirewallRule& rule) {
    // Same guarantor as populateRuleDirectionActionAndProtocol: the sole caller
    // rejects a null INetFwRule first.
    Q_ASSERT(p_rule);
    // Application, service, and profile scope which program/service/network the
    // rule applies to; a failed getter leaves the scope unknown, so flag the rule
    // incomplete (B9-10). Grouping is a display label and is not flagged.
    BSTR app_path = nullptr;
    if (SUCCEEDED(p_rule->get_ApplicationName(&app_path))) {
        rule.applicationPath = bstrToQString(app_path);
        SysFreeString(app_path);
    } else {
        rule.complete = false;
    }

    BSTR svc_name = nullptr;
    if (SUCCEEDED(p_rule->get_ServiceName(&svc_name))) {
        rule.serviceName = bstrToQString(svc_name);
        SysFreeString(svc_name);
    } else {
        rule.complete = false;
    }

    LONG profiles = 0;
    if (SUCCEEDED(p_rule->get_Profiles(&profiles))) {
        rule.profiles = static_cast<int>(profiles);
    } else {
        rule.complete = false;
    }

    BSTR grouping = nullptr;
    if (SUCCEEDED(p_rule->get_Grouping(&grouping))) {
        rule.grouping = bstrToQString(grouping);
        SysFreeString(grouping);
    }
}

bool tryExtractFirewallRuleFromVariant(const VARIANT& var, FirewallRule& out_rule) {
    if (var.vt != VT_DISPATCH || var.pdispVal == nullptr) {
        return false;
    }

    ComPtr<INetFwRule> p_rule;
    const HRESULT hr = var.pdispVal->QueryInterface(__uuidof(INetFwRule),
                                                    reinterpret_cast<void**>(p_rule.put()));
    if (FAILED(hr) || !p_rule) {
        return false;
    }

    FirewallRule rule;
    populateRuleIdentity(p_rule.get(), rule);
    populateRuleDirectionActionAndProtocol(p_rule.get(), rule);
    populateRulePortsAndAddresses(p_rule.get(), rule);
    populateRuleAppAndProfileInfo(p_rule.get(), rule);
    out_rule = std::move(rule);
    return true;
}

bool tryParsePortValue(const QString& s, uint16_t& port) {
    bool ok = false;
    const int value = s.trimmed().toInt(&ok);
    if (!ok || value < 0 || value > kMaxPortValue) {
        return false;
    }
    port = static_cast<uint16_t>(value);
    return true;
}

bool tryParsePortRange(const QString& s, int& start, int& end) {
    // Both callers (parsePorts, portExprHasUnknownToken) split on ',' with
    // SkipEmptyParts and `continue` on an empty trimmed token before calling.
    Q_ASSERT(!s.isEmpty());
    if (!s.contains(QLatin1Char('-'))) {
        return false;
    }

    const auto parts = s.split(QLatin1Char('-'));
    if (parts.size() != kPortRangePartCount) {
        return false;
    }

    bool ok1 = false;
    bool ok2 = false;
    start = parts[0].trimmed().toInt(&ok1);
    end = parts[1].trimmed().toInt(&ok2);
    if (!ok1 || !ok2) {
        return false;
    }

    if (start < 0 || end > kMaxPortValue || start > end) {
        return false;
    }
    return true;
}

void markPortRange(std::bitset<kMaxPortValue + 1>& seen, int start, int end) {
    for (int p = start; p <= end; ++p) {
        seen.set(static_cast<std::size_t>(p));
    }
}

// True if any comma-separated token in the expression is neither a numeric port
// nor a numeric range -- i.e. a named service (e.g. "RPC", "RPC-EPMap") that
// parsePorts silently drops. portsOverlap needs this because "80,RPC" and
// "443,RPC" parse to [80] vs [443] (disjoint) yet share the named RPC scope, so
// the pair cannot be proven disjoint and must be treated as overlapping (B9-11).
[[nodiscard]] bool portExprHasUnknownToken(const QString& port_str) {
    const auto parts = port_str.split(QLatin1Char(','), Qt::SkipEmptyParts);
    return std::ranges::any_of(parts, [](const QString& part) {
        const auto trimmed = part.trimmed();
        if (trimmed.isEmpty()) {
            return false;
        }
        int start = 0;
        int end = 0;
        if (tryParsePortRange(trimmed, start, end)) {
            return false;
        }
        uint16_t port = 0;
        return !tryParsePortValue(trimmed, port);
    });
}

// True if the two parsed port sets share at least one concrete port. Split out of
// portsOverlap so that function stays within the complexity budget.
[[nodiscard]] bool portVectorsIntersect(const QVector<uint16_t>& a, const QVector<uint16_t>& b) {
    return std::ranges::any_of(a, [&b](uint16_t port) { return b.contains(port); });
}

// True when the pair cannot be proven disjoint before parsing and portsOverlap must fail SAFE
// to "overlap" without expanding either expression. Split out of portsOverlap so that function
// stays within the complexity budget (B9-11).
[[nodiscard]] bool portExprPairMustFailSafeToOverlap(const QString& a, const QString& b) {
    // Fail SAFE on a pathologically long expression: a conflict detector must not be turned
    // into a DoS by a rule carrying thousands of port tokens, and it must never hide a
    // conflict, so treat an over-cap expression as overlapping rather than expanding it (B9-11).
    if (a.count(QLatin1Char(',')) >= kMaxPortTokens ||
        b.count(QLatin1Char(',')) >= kMaxPortTokens) {
        return true;
    }

    // A MIXED named/numeric expression (e.g. "80,RPC" vs "443,RPC") parses to
    // disjoint numeric sets but shares the named scope, which parsePorts drops. If
    // either side carries an unrecognized token we cannot prove disjointness, so
    // fail SAFE to overlap. The all-tokens-unknown case is also covered here, so
    // the post-parse isEmpty() fail-safe in portsOverlap only remains for defensive
    // belt-and-suspenders (e.g. an expression of only separators) (B9-11).
    if (portExprHasUnknownToken(a) || portExprHasUnknownToken(b)) {
        return true;
    }

    return false;
}
}  // namespace

FirewallRuleAuditor::FirewallRuleAuditor(QObject* parent) : QObject(parent) {}

void FirewallRuleAuditor::cancel() {
    m_cancelled.store(true);
}

void FirewallRuleAuditor::enumerateRules() {
    m_cancelled.store(false);
    m_rules = enumerateViaCOM();

    // Do not emit a clean result over a failed enumeration: errorOccurred already
    // fired, and emitting an empty rulesEnumerated would let a broken audit read
    // as "no rules" (B9-09). An empty-but-successful enumeration still emits.
    if (!m_cancelled.load() && m_enumeration_ok) {
        Q_EMIT rulesEnumerated(m_rules);
    }
}

void FirewallRuleAuditor::detectConflicts() {
    // Standalone analysis must not emit a clean result over a rule set that came
    // from a FAILED enumeration -- that would look like "no conflicts" on a broken
    // audit (fail-open). fullAudit gates on this too (B9-09).
    if (!m_enumeration_ok) {
        Q_EMIT errorOccurred(
            QStringLiteral("Cannot detect conflicts: the last firewall enumeration failed."));
        return;
    }
    m_cancelled.store(false);
    const auto conflicts = findConflicts(m_rules);
    if (m_cancelled.load()) {
        // findConflicts breaks on cancel with PARTIAL results; do not emit them as
        // a complete analysis. Surface the cancellation instead.
        Q_EMIT errorOccurred(QStringLiteral("Firewall conflict detection was canceled."));
        return;
    }
    Q_EMIT conflictsDetected(conflicts);
}

void FirewallRuleAuditor::analyzeGaps() {
    // Same fail-closed gate as detectConflicts: never emit a clean gap result over
    // a failed enumeration's (stale/empty) rule set.
    if (!m_enumeration_ok) {
        Q_EMIT errorOccurred(
            QStringLiteral("Cannot analyze gaps: the last firewall enumeration failed."));
        return;
    }
    m_cancelled.store(false);
    const auto gaps = findGaps(m_rules);
    Q_EMIT gapsAnalyzed(gaps);
}

void FirewallRuleAuditor::fullAudit() {
    m_cancelled.store(false);
    m_rules = enumerateViaCOM();

    if (m_cancelled.load()) {
        // A canceled enumeration yields a TRUNCATED rule set. Emitting
        // auditComplete({},{},{}) let the controller cache/log it as a clean
        // "0 rules, 0 conflicts, 0 gaps" audit (fail-open). Surface the
        // cancellation and emit nothing, mirroring the enumeration-failed path.
        Q_EMIT errorOccurred(QStringLiteral("Firewall audit was canceled before completion."));
        return;
    }
    if (!m_enumeration_ok) {
        // Enumeration failed (errorOccurred already fired). Do NOT emit a clean
        // empty auditComplete -- a failed security audit must not look clean
        // (B9-09).
        return;
    }

    const auto conflicts = findConflicts(m_rules);
    const auto gaps = findGaps(m_rules);

    if (m_cancelled.load()) {
        // Canceled DURING conflict/gap analysis -> conflicts/gaps are partial.
        // Surface the cancellation instead of presenting partial results as a
        // complete audit.
        Q_EMIT errorOccurred(QStringLiteral("Firewall audit was canceled before completion."));
        return;
    }

    Q_EMIT auditComplete(m_rules, conflicts, gaps);
}

QVector<FirewallRule> FirewallRuleAuditor::findRulesByPort(
    uint16_t port, FirewallRule::Direction direction) const {
    QVector<FirewallRule> matching;

    for (const auto& rule : m_rules) {
        if (rule.direction != direction) {
            continue;
        }

        // Use the shared coverage helper so an empty LocalPorts (Windows default
        // "no port restriction" == ALL ports) matches too, not just literal "*"
        // (B9-12): an all-ports rule genuinely applies to `port`.
        if (localPortsCoverPort(rule.localPorts, port)) {
            matching.append(rule);
        }
    }
    return matching;
}

QVector<FirewallRule> FirewallRuleAuditor::findRulesByApplication(const QString& app_path) const {
    QVector<FirewallRule> matching;
    for (const auto& rule : m_rules) {
        if (rule.applicationPath.contains(app_path, Qt::CaseInsensitive)) {
            matching.append(rule);
        }
    }
    return matching;
}

QVector<FirewallRule> FirewallRuleAuditor::findRulesByName(const QString& name_filter) const {
    QVector<FirewallRule> matching;
    for (const auto& rule : m_rules) {
        if (rule.name.contains(name_filter, Qt::CaseInsensitive)) {
            matching.append(rule);
        }
    }
    return matching;
}

namespace {

// The returned enumerator is only usable while the caller's apartment stays initialized.
// reference_wrapper is non-null and cannot bind a temporary, so CoUninitialize cannot land before
// the caller has finished enumerating.
std::optional<ComPtr<IEnumVARIANT>> initFirewallRuleEnumerator(
    std::reference_wrapper<ComInitializer> com, QString& error_out) {
    if (!com.get().ok()) {
        error_out = QStringLiteral("Failed to initialize COM");
        return std::nullopt;
    }

    ComPtr<INetFwPolicy2> p_policy;
    HRESULT hr = CoCreateInstance(__uuidof(NetFwPolicy2),
                                  nullptr,
                                  CLSCTX_INPROC_SERVER,
                                  __uuidof(INetFwPolicy2),
                                  reinterpret_cast<void**>(p_policy.put()));
    if (FAILED(hr) || !p_policy) {
        error_out =
            QStringLiteral("Failed to access firewall policy (HRESULT 0x%1)")
                .arg(static_cast<quint32>(hr), kHResultHexWidth, kHexBase, QLatin1Char('0'));
        return std::nullopt;
    }

    ComPtr<INetFwRules> p_rules;
    hr = p_policy->get_Rules(p_rules.put());
    if (FAILED(hr) || !p_rules) {
        error_out = QStringLiteral("Failed to enumerate firewall rules");
        return std::nullopt;
    }

    ComPtr<IUnknown> p_enumerator;
    hr = p_rules->get__NewEnum(p_enumerator.put());
    if (FAILED(hr) || !p_enumerator) {
        // Fail CLOSED: set error_out so enumerateViaCOM emits errorOccurred. Reporting an
        // empty rule set as a successful "clean" audit here would be a dangerous fail-open for
        // a security audit (mirrors the CoCreateInstance/get_Rules failures above, which also
        // set error_out).
        error_out =
            QStringLiteral("Failed to acquire firewall rule enumerator (HRESULT 0x%1)")
                .arg(static_cast<quint32>(hr), kHResultHexWidth, kHexBase, QLatin1Char('0'));
        return std::nullopt;
    }

    ComPtr<IEnumVARIANT> p_variant;
    hr = p_enumerator->QueryInterface(__uuidof(IEnumVARIANT),
                                      reinterpret_cast<void**>(p_variant.put()));
    if (FAILED(hr) || !p_variant) {
        error_out =
            QStringLiteral("Failed to acquire firewall rule iterator (HRESULT 0x%1)")
                .arg(static_cast<quint32>(hr), kHResultHexWidth, kHexBase, QLatin1Char('0'));
        return std::nullopt;
    }
    return p_variant;
}

}  // namespace

bool FirewallRuleAuditor::handleEnumerationBreak(HRESULT next_hr, int dropped) {
    // A clean end is SUCCEEDED (S_OK/S_FALSE) with fetched == 0. A FAILED Next means the
    // enumeration broke partway: fail CLOSED (return true -> caller returns empty) rather than
    // silently reporting a TRUNCATED rule set as a complete audit. A cooperative cancel leaves
    // next_hr SUCCEEDED and is handled by fullAudit's separate m_cancelled check.
    if (FAILED(next_hr)) {
        m_enumeration_ok = false;
        Q_EMIT errorOccurred(
            QStringLiteral("Firewall rule enumeration failed partway (HRESULT 0x%1)")
                .arg(static_cast<quint32>(next_hr), kHResultHexWidth, kHexBase, QLatin1Char('0')));
        return true;
    }
    // A dropped rule (COM object entirely unreadable) silently shrinks the audit, so fail
    // CLOSED exactly like a partway break: mark the enumeration not-OK so no clean result is
    // emitted over a truncated rule set (B9-12).
    if (dropped > 0) {
        m_enumeration_ok = false;
        Q_EMIT errorOccurred(QStringLiteral("Dropped %1 that could not be read at all; the "
                                            "audit is incomplete.")
                                 .arg(firewallRulesCount(dropped)));
        return true;
    }
    return false;
}

QVector<FirewallRule> FirewallRuleAuditor::enumerateViaCOM() {
    QVector<FirewallRule> rules;
    m_enumeration_ok = true;

    ComInitializer com;
    QString error_msg;
    auto enumerator = initFirewallRuleEnumerator(std::ref(com), error_msg);
    if (!enumerator) {
        m_enumeration_ok = false;
        if (!error_msg.isEmpty()) {
            Q_EMIT errorOccurred(error_msg);
        }
        return rules;
    }

    ULONG fetched = 0;
    VariantHolder var;
    int dropped = 0;
    HRESULT next_hr = (*enumerator)->Next(1, &var.var, &fetched);
    while (SUCCEEDED(next_hr) && fetched > 0) {
        if (m_cancelled.load()) {
            break;
        }

        FirewallRule rule;
        if (tryExtractFirewallRuleFromVariant(var.var, rule)) {
            rules.append(rule);
        } else {
            // The COM object for this element could not be obtained at all
            // (non-dispatch variant or a failed QueryInterface to INetFwRule).
            // Unlike a partial-read rule it is not even present to be flagged --
            // it is DROPPED, silently shrinking the audit.
            ++dropped;
        }
        var.reset();
        next_hr = (*enumerator)->Next(1, &var.var, &fetched);
    }

    if (m_cancelled.load()) {
        // A cooperative cancel breaks the loop with a SUCCEEDED next_hr, so
        // handleEnumerationBreak would not catch it. Mark the enumeration NOT ok and return
        // empty: otherwise a later standalone detectConflicts()/analyzeGaps() (which gate only
        // on m_enumerationOk) would analyze this TRUNCATED rule set as a complete audit
        // (fail-open). enumerateRules()/fullAudit() already suppress their own emit on cancel;
        // this closes the separate standalone-analysis path.
        m_enumeration_ok = false;
        return {};
    }

    if (handleEnumerationBreak(next_hr, dropped)) {
        return {};
    }

    // Surface rules whose COM getters partially failed: their fields hold
    // defaults that may misrepresent the rule, so the audit must not present them
    // as fully-read fact (B9-10). This is a warning, not an enumeration failure,
    // so the (flagged) rules are still returned.
    const auto incomplete = std::count_if(rules.cbegin(), rules.cend(), [](const FirewallRule& r) {
        return !r.complete;
    });
    if (incomplete > 0) {
        Q_EMIT errorOccurred(QStringLiteral("%1 could not be fully read; rule "
                                            "attributes may be incomplete.")
                                 .arg(firewallRulesCount(incomplete)));
    }

    return rules;
}

static bool protocolsOverlap(FirewallRule::Protocol proto_a, FirewallRule::Protocol proto_b) {
    // Two Other==Other rules (e.g. GRE vs ESP) may be different unmodeled protocols
    // yet compare equal, producing a phantom conflict. This is a conservative
    // OVER-report that never HIDES a real conflict, so it stays fail-safe. Proving
    // them distinct would require storing the raw protocol number on FirewallRule
    // (network_diagnostic_types.h), and treating Other!=Other would instead HIDE a
    // real GRE-vs-GRE conflict -- a fail-open we must not introduce (finding 7).
    if (proto_a == proto_b) {
        return true;
    }
    return proto_a == FirewallRule::Protocol::Any || proto_b == FirewallRule::Protocol::Any;
}

static bool profilesOverlap(int profiles_a, int profiles_b) {
    // 0 means the profile mask was not read; treat as "overlaps everything" (conservative -- never
    // hide a real conflict). Two disjoint masks (e.g. Domain=1 vs Public=4) never apply together.
    if (profiles_a == 0 || profiles_b == 0) {
        return true;
    }
    return (profiles_a & profiles_b) != 0;
}

static bool applicationPathsMatch(const QString& path_a, const QString& path_b) {
    if (path_a.isEmpty() || path_b.isEmpty()) {
        return true;
    }
    return path_a.compare(path_b, Qt::CaseInsensitive) == 0;
}

// Two rules bound to DIFFERENT non-empty services do not apply to the same
// traffic, so they cannot conflict. An empty service means "any" and matches.
static bool servicesMatch(const QString& svc_a, const QString& svc_b) {
    if (svc_a.isEmpty() || svc_b.isEmpty()) {
        return true;
    }
    return svc_a.compare(svc_b, Qt::CaseInsensitive) == 0;
}

bool FirewallRuleAuditor::rulesConflict(const FirewallRule& a, const FirewallRule& b) {
    if (!a.enabled || !b.enabled) {
        return false;
    }
    // A conflict is a same-direction Allow-vs-Block pair whose scope overlaps.
    if (a.direction != b.direction || a.action == b.action) {
        return false;
    }
    if (!profilesOverlap(a.profiles, b.profiles) || !protocolsOverlap(a.protocol, b.protocol)) {
        return false;
    }
    // Both the LOCAL and the REMOTE port ranges must overlap; a rule pair that
    // differs only on remote ports (e.g. remote 80 vs 443) does NOT conflict --
    // remote ports were previously ignored, producing false conflicts (B9-11).
    if (!portsOverlap(a.localPorts, b.localPorts) || !portsOverlap(a.remotePorts, b.remotePorts)) {
        return false;
    }
    // Different applications or services scope the rules to disjoint traffic.
    // Addresses are conservatively assumed to overlap (proving CIDR disjointness
    // is out of scope), so they never HIDE a conflict.
    return applicationPathsMatch(a.applicationPath, b.applicationPath) &&
           servicesMatch(a.serviceName, b.serviceName);
}

QString FirewallRuleAuditor::conflictPortsText(const QString& a, const QString& b) {
    const auto any_port = [](const QString& ports) {
        return ports.trimmed().isEmpty() || ports.trimmed() == QLatin1String("*");
    };
    if (any_port(a) && any_port(b)) {
        return QStringLiteral("every port");
    }
    if (any_port(a) || a == b) {
        return QStringLiteral("local ports %1").arg(b);
    }
    return any_port(b) ? QStringLiteral("local ports %1").arg(a)
                       : QStringLiteral("local ports %1 and %2").arg(a, b);
}

static FirewallConflict buildConflict(const FirewallRule& a, const FirewallRule& b) {
    FirewallConflict conflict;
    conflict.ruleA = a;
    conflict.ruleB = b;

    const auto action_a = (a.action == FirewallRule::Action::Allow) ? QStringLiteral("ALLOW")
                                                                    : QStringLiteral("BLOCK");
    const auto action_b = (b.action == FirewallRule::Action::Allow) ? QStringLiteral("ALLOW")
                                                                    : QStringLiteral("BLOCK");

    conflict.conflictDescription =
        QStringLiteral("\"%1\" (%2) conflicts with \"%3\" (%4) on %5")
            .arg(a.name,
                 action_a,
                 b.name,
                 action_b,
                 FirewallRuleAuditor::conflictPortsText(a.localPorts, b.localPorts));

    if (!a.applicationPath.isEmpty() &&
        a.applicationPath.compare(b.applicationPath, Qt::CaseInsensitive) == 0) {
        conflict.severity = FirewallConflict::Severity::Critical;
    } else if (a.localPorts == b.localPorts) {
        conflict.severity = FirewallConflict::Severity::Warning;
    } else {
        conflict.severity = FirewallConflict::Severity::Info;
    }

    return conflict;
}

QVector<FirewallConflict> FirewallRuleAuditor::findConflicts(
    const QVector<FirewallRule>& rules) const {
    QVector<FirewallConflict> conflicts;

    for (int i = 0; i < rules.size(); ++i) {
        if (m_cancelled.load()) {
            break;
        }
        for (int j = i + 1; j < rules.size(); ++j) {
            if (rulesConflict(rules[i], rules[j])) {
                conflicts.append(buildConflict(rules[i], rules[j]));
            }
        }
    }

    return conflicts;
}

QVector<FirewallGap> FirewallRuleAuditor::findGaps(const QVector<FirewallRule>& rules) const {
    QVector<FirewallGap> gaps;
    checkRdpGap(rules, gaps);
    checkIcmpGap(rules, gaps);
    checkWildcardGap(rules, gaps);
    checkSmbGap(rules, gaps);
    checkDisabledBlockGap(rules, gaps);
    return gaps;
}

void FirewallRuleAuditor::checkRdpGap(const QVector<FirewallRule>& rules,
                                      QVector<FirewallGap>& gaps) const {
    for (const auto& rule : rules) {
        if (!rule.enabled || rule.action != FirewallRule::Action::Allow) {
            continue;
        }
        if (rule.direction != FirewallRule::Direction::Inbound) {
            continue;
        }
        if (!localPortsCoverPort(rule.localPorts, kRdpPort)) {
            continue;
        }
        if (rule.remoteAddresses != QStringLiteral("*") && !rule.remoteAddresses.isEmpty()) {
            continue;
        }
        FirewallGap gap;
        gap.description = QStringLiteral("RDP (port 3389) is open to all addresses");
        gap.recommendation =
            QStringLiteral("Restrict RDP access to specific IP ranges or use a VPN");
        gap.severity = FirewallGap::Severity::Warning;
        gaps.append(gap);
        return;
    }
}

void FirewallRuleAuditor::checkIcmpGap(const QVector<FirewallRule>& rules,
                                       QVector<FirewallGap>& gaps) const {
    for (const auto& rule : rules) {
        if (!rule.enabled) {
            continue;
        }
        if (rule.protocol != FirewallRule::Protocol::ICMPv4) {
            continue;
        }
        if (rule.action == FirewallRule::Action::Block) {
            return;
        }
    }
    FirewallGap gap;
    gap.description = QStringLiteral("No explicit ICMP block rules found");
    gap.recommendation =
        QStringLiteral("Consider adding ICMP rate limiting on public-facing networks");
    gap.severity = FirewallGap::Severity::Info;
    gaps.append(gap);
}

void FirewallRuleAuditor::checkWildcardGap(const QVector<FirewallRule>& rules,
                                           QVector<FirewallGap>& gaps) const {
    int wildcard_rules = 0;
    for (const auto& rule : rules) {
        if (!rule.enabled || rule.action != FirewallRule::Action::Allow) {
            continue;
        }
        // An empty LocalPorts is the Windows default "no port restriction" == ALL
        // ports, exactly as permissive as literal "*". Counting only "*" undercounted
        // the equally-permissive empty-all-ports rules (B9-12).
        if (rule.applicationPath.isEmpty() &&
            (rule.localPorts.isEmpty() || rule.localPorts == QStringLiteral("*"))) {
            wildcard_rules++;
        }
    }
    if (wildcard_rules <= kWildcardRuleWarningThreshold) {
        return;
    }
    FirewallGap gap;
    gap.description = QStringLiteral("%1 rules allow all ports without application restrictions")
                          .arg(wildcard_rules);
    gap.recommendation =
        QStringLiteral("Review and restrict overly permissive rules to specific applications");
    gap.severity = FirewallGap::Severity::Warning;
    gaps.append(gap);
}

void FirewallRuleAuditor::checkSmbGap(const QVector<FirewallRule>& rules,
                                      QVector<FirewallGap>& gaps) const {
    for (const auto& rule : rules) {
        if (!rule.enabled || rule.action != FirewallRule::Action::Allow) {
            continue;
        }
        if (rule.direction != FirewallRule::Direction::Inbound) {
            continue;
        }
        // A wildcard ("*") OR empty port rule allows ALL ports, which includes SMB
        // (445); matching only the explicit-445 case missed an all-ports rule that
        // exposes SMB on Public just as much (B9-11/B9-12), mirroring checkRdpGap.
        if (!localPortsCoverPort(rule.localPorts, kSmbPort)) {
            continue;
        }
        if ((rule.profiles & static_cast<int>(FirewallRule::Profile::Public)) != 0) {
            FirewallGap gap;
            gap.description = QStringLiteral("SMB (port 445) is allowed on Public profile");
            gap.recommendation = QStringLiteral(
                "Disable SMB on Public networks to prevent lateral movement attacks");
            gap.severity = FirewallGap::Severity::Warning;
            gaps.append(gap);
            return;
        }
    }
}

void FirewallRuleAuditor::checkDisabledBlockGap(const QVector<FirewallRule>& rules,
                                                QVector<FirewallGap>& gaps) const {
    int disabled_block_rules = 0;
    for (const auto& rule : rules) {
        if (rule.enabled) {
            continue;
        }
        if (rule.action == FirewallRule::Action::Block) {
            disabled_block_rules++;
        }
    }
    if (disabled_block_rules <= kDisabledBlockRuleWarningThreshold) {
        return;
    }
    FirewallGap gap;
    gap.description = QStringLiteral("%1 block rules are disabled").arg(disabled_block_rules);
    gap.recommendation = QStringLiteral(
        "Review disabled block rules -- they may have been turned off inadvertently");
    gap.severity = FirewallGap::Severity::Info;
    gaps.append(gap);
}

QVector<uint16_t> FirewallRuleAuditor::parsePorts(const QString& port_str) {
    QVector<uint16_t> ports;

    // An empty port string is LEGITIMATE input, not a precondition violation: most Windows firewall
    // rules place no port restriction, so localPorts is empty, and checkRdpGap/checkSmbGap call
    // this unconditionally. (A prior Q_ASSERT(!isEmpty()) here fired abort() -> __fastfail
    // 0xC0000409 in Debug on any host whose enumerated rules include an enabled inbound-allow rule
    // with no ports.)
    if (port_str.isEmpty() || port_str == QStringLiteral("*")) {
        return ports;
    }

    // Bound expansion against a hostile LocalPorts (e.g. "0-65535" repeated many times): there
    // are only 65536 possible ports, so a presence bitset dedups and hard-caps memory to a few
    // KB regardless of the expression's size. Callers (portsOverlap/localPortsCoverPort) apply
    // the kMaxPortTokens cap that bounds the CPU of the range loops feeding this.
    std::bitset<kMaxPortValue + 1> seen;
    const auto parts = port_str.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const auto& part : parts) {
        const auto trimmed = part.trimmed();
        if (trimmed.isEmpty()) {
            continue;
        }

        int start = 0;
        int end = 0;
        if (tryParsePortRange(trimmed, start, end)) {
            markPortRange(seen, start, end);
            continue;
        }

        uint16_t port = 0;
        if (tryParsePortValue(trimmed, port)) {
            seen.set(port);
        }
    }

    for (int p = 0; p <= kMaxPortValue; ++p) {
        if (seen.test(static_cast<std::size_t>(p))) {
            ports.append(static_cast<uint16_t>(p));
        }
    }
    return ports;
}

bool FirewallRuleAuditor::localPortsCoverPort(const QString& local_ports, uint16_t port) {
    // An empty LocalPorts is the Windows default "no port restriction" == ALL
    // ports, which includes `port`; treat it as a wildcard exactly like "*"
    // (mirrors portsOverlap). Missing the empty case made an all-ports RDP/SMB
    // allow rule skip its gap check and silently hide the exposure (B9-12).
    if (local_ports.isEmpty() || local_ports == QStringLiteral("*")) {
        return true;
    }
    // Fail SAFE past the token cap: for a gap check, assume a pathologically long expression
    // DOES cover the port (flag the exposure) rather than expanding it into a DoS (B9-12).
    if (local_ports.count(QLatin1Char(',')) >= kMaxPortTokens) {
        return true;
    }
    return parsePorts(local_ports).contains(port);
}

bool FirewallRuleAuditor::portsOverlap(const QString& a, const QString& b) {
    // Wildcard matches everything
    if (a == QStringLiteral("*") || b == QStringLiteral("*") || a.isEmpty() || b.isEmpty()) {
        return true;
    }

    // Before parsing, an over-cap expression (DoS) or a partly-named one (whose named scope
    // parsePorts drops) cannot be proven disjoint, so fail SAFE to overlap without expanding
    // it (B9-11).
    if (portExprPairMustFailSafeToOverlap(a, b)) {
        return true;
    }

    const auto ports_a = parsePorts(a);
    const auto ports_b = parsePorts(b);

    // A non-empty, non-wildcard expression that parsed to NO ports is an
    // unrecognized form (e.g. a named service like "RPC"/"RPC-EPMap"). We cannot
    // prove it disjoint, so treat it as overlapping rather than hiding a possible
    // conflict -- a conflict detector must fail SAFE, not fail-open to no-overlap
    // (B9-11).
    if (ports_a.isEmpty() || ports_b.isEmpty()) {
        return true;
    }

    return portVectorsIntersect(ports_a, ports_b);
}

}  // namespace sak
