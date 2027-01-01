// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/approval/ai_permission_engine.h"

#include <QCryptographicHash>

#include <array>
#include <cstddef>

namespace sak::ai {

namespace {

using Verdict = AiPermissionVerdict;
using SettledBy = AiPermissionSettledBy;

// The command path's own refusal in Chat and Research (its tool error is
// {"error":"Local execution disabled"}), kept word for word.
constexpr QLatin1StringView kLocalExecutionDisabled{"Local execution disabled"};
constexpr QLatin1StringView kInvalidMode{"Tool calls are refused: the access mode is not valid"};
constexpr QLatin1StringView kUnattendedUnconfirmed{
    "Unattended was not confirmed for this session; confirm it or switch to Assisted"};
constexpr QLatin1StringView kCatastrophicNote{
    "This step can erase data or stop Windows from starting; it needs its own confirmation"};
constexpr QLatin1StringView kObfuscatedNote{
    "This command hides what it does (encoded or downloaded code); read it before allowing it"};
constexpr QLatin1StringView kDesktopControlNote{
    "This tool types, clicks or writes the clipboard in another app; watch what it will do first"};
constexpr QLatin1StringView kPolicyBlocked{"Tool policy blocked this call"};
// The command path's lease refusal, kept word for word.
constexpr QLatin1StringView kLeaseUnavailable{"mutating lease manager is unavailable"};

constexpr QLatin1StringView kAllowOnceLabel{"Allow once"};
constexpr QLatin1StringView kAllowSessionLabelPrefix{"Allow for this session:"};
constexpr QLatin1StringView kRejectLabel{"Reject"};

/// One step's say: pass (Allow), ask or deny, and why.
struct Step {
    Verdict verdict{Verdict::Allow};
    SettledBy settled_by{SettledBy::Mode};
    QString reason;
    QString notice;
    bool catastrophic{false};
};

Step pass() {
    return {};
}

Step ask(SettledBy settled_by, const QString& reason) {
    return Step{.verdict = Verdict::Ask, .settled_by = settled_by, .reason = reason, .notice = {}};
}

Step deny(SettledBy settled_by, const QString& reason) {
    return Step{.verdict = Verdict::Deny, .settled_by = settled_by, .reason = reason, .notice = {}};
}

bool changesThePc(AiToolClass tool_class) {
    return tool_class == AiToolClass::Edit || tool_class == AiToolClass::Shell;
}

Step forbidStep(const AiPermissionQuery& query) {
    return query.guard_block_error.isEmpty() ? pass()
                                             : deny(SettledBy::Forbid, query.guard_block_error);
}

Step modeStep(const AiPermissionQuery& query,
              AiAccessMode mode,
              const AiPermissionSessionState& state) {
    switch (mode) {
    case AiAccessMode::ChatAndResearch:
        return changesThePc(query.tool_class) ? deny(SettledBy::ModeDeny, kLocalExecutionDisabled)
                                              : pass();
    case AiAccessMode::AssistedFullAccess:
        return changesThePc(query.tool_class) ? ask(SettledBy::Mode, QString()) : pass();
    case AiAccessMode::UnattendedFullAccess:
        return state.unattended_confirmed
                   ? pass()
                   : deny(SettledBy::UnattendedUnconfirmed, kUnattendedUnconfirmed);
    case AiAccessMode::Invalid:
        break;
    }
    return deny(SettledBy::ModeDeny, kInvalidMode);
}

Step catastrophicStep(const AiPermissionQuery& query, AiAccessMode mode) {
    if (mode == AiAccessMode::AssistedFullAccess) {
        Step step = ask(SettledBy::Catastrophic, kCatastrophicNote);
        step.catastrophic = true;
        return step;
    }
    if (mode == AiAccessMode::UnattendedFullAccess) {
        // Never asked and never run: the tool error goes to the model, the notice to the chat,
        // and the run goes on with its next step (D-C6).
        Step step = deny(SettledBy::UnattendedCatastrophic, kAiUnattendedCatastrophicRefusal);
        step.notice = QStringLiteral(
                          "Unattended refused %1, a step that can erase data or stop "
                          "Windows from starting. Switch to Assisted to run it.")
                          .arg(query.tool_name);
        step.catastrophic = true;
        return step;
    }
    return deny(SettledBy::ModeDeny, kLocalExecutionDisabled);
}

/// Unattended's refusal in place of a question: the tool error for the model, one line for the
/// chat. The call never reaches the broker, and the run goes on with its next step (D-C6).
Step unattendedRefusal(SettledBy settled_by, QLatin1StringView reason, const QString& notice) {
    Step step = deny(settled_by, reason);
    step.notice = notice;
    return step;
}

Step obfuscatedStep(const AiPermissionQuery& query,
                    AiAccessMode mode,
                    const AiPermissionSessionState& state) {
    // The classifier reads command lines, so only the classes that change the PC carry the flag;
    // a read-class tool never asks. Chat already refused the command. A pinned built-in workflow
    // step's indirection (`& $tool`) is the app's own shipped text, so it passes this step only.
    if (!query.obfuscated || !changesThePc(query.tool_class) ||
        AiPermissionEngine::provenanceHonored(query, state)) {
        return pass();
    }
    if (mode == AiAccessMode::AssistedFullAccess) {
        return ask(SettledBy::Obfuscated, kObfuscatedNote);
    }
    if (mode == AiAccessMode::UnattendedFullAccess) {
        // Owner ruling F2: what the catastrophic check cannot see inside (encoded or downloaded
        // code) is refused like a catastrophic step.
        return unattendedRefusal(
            SettledBy::UnattendedObfuscated,
            kAiUnattendedUninspectableRefusal,
            QStringLiteral("Unattended refused %1: its command cannot be inspected (encoded or "
                           "downloaded code). Switch to Assisted to run it.")
                .arg(query.tool_name));
    }
    return pass();
}

Step desktopControlStep(const AiPermissionQuery& query, AiAccessMode mode) {
    if (!query.desktop_control || !changesThePc(query.tool_class)) {
        return pass();
    }
    if (mode == AiAccessMode::AssistedFullAccess) {
        return ask(SettledBy::DesktopControl, kDesktopControlNote);
    }
    if (mode == AiAccessMode::UnattendedFullAccess) {
        // Owner ruling F4: input and clipboard can drive another app into a destructive action
        // no gate here can see.
        return unattendedRefusal(
            SettledBy::UnattendedDesktopControl,
            kAiUnattendedDesktopControlRefusal,
            QStringLiteral("Unattended refused %1: it drives another app or the clipboard. "
                           "Switch to Assisted to run it.")
                .arg(query.tool_name));
    }
    return pass();
}

/// The step for what a confirmation or a refusal must cover beyond the mode: a catastrophic call,
/// a command that cannot be inspected, a tool that drives other apps, in that order.
Step inspectionStep(const AiPermissionQuery& query,
                    AiAccessMode mode,
                    const AiPermissionSessionState& state) {
    if (query.policy_decision.catastrophic_change) {
        return catastrophicStep(query, mode);
    }
    const Step obfuscated = obfuscatedStep(query, mode, state);
    return obfuscated.verdict != Verdict::Allow ? obfuscated : desktopControlStep(query, mode);
}

Step sensitivePackageStep(const AiPermissionQuery& query, AiAccessMode mode) {
    // Unattended skips this per-step question (D-C6); Chat already refused the command.
    if (query.guard_approval_reason.isEmpty() || !changesThePc(query.tool_class) ||
        mode != AiAccessMode::AssistedFullAccess) {
        return pass();
    }
    return ask(SettledBy::SensitivePackage, query.guard_approval_reason);
}

Step policyStep(const AiPermissionQuery& query) {
    // A catastrophic call comes back not allowed until a human confirms it: that is the human
    // gate the catastrophic step answers, not a policy refusal.
    const AiToolPolicyDecision& decision = query.policy_decision;
    if (decision.allowed || decision.catastrophic_change) {
        return pass();
    }
    return deny(SettledBy::Policy,
                decision.reason.isEmpty() ? QString(kPolicyBlocked) : decision.reason);
}

Step leaseStep(const AiPermissionQuery& query, const AiPermissionSessionState& state) {
    return query.policy_decision.requires_lease && !state.lease_manager_available
               ? deny(SettledBy::Lease, kLeaseUnavailable)
               : pass();
}

/// The card's choices: allow once, the session rule where one may answer later, reject.
QList<AiApprovalChoice> choicesFor(const AiPermissionQuery& query, bool offers_session_rule) {
    QList<AiApprovalChoice> choices;
    choices.append(AiApprovalChoice{
        .choice_id = QString(kAiApprovalChoiceAllowOnce),
        .label = QString(kAllowOnceLabel),
        .decision = QString(kAiApprovalDecisionApproved),
        .scope = QString(kAiApprovalScopeOnce),
        .accepts_feedback = {},
        .rule_preview = {},
    });
    if (offers_session_rule) {
        const QString label = QString(kAllowSessionLabelPrefix) + QLatin1Char(' ') +
                              (query.rule_key.isEmpty() ? query.tool_name : query.rule_key);
        choices.append(AiApprovalChoice{
            .choice_id = QString(kAiApprovalChoiceAllowSession),
            .label = label,
            .decision = QString(kAiApprovalDecisionSessionRule),
            .scope = QString(kAiApprovalScopeSession),
            .accepts_feedback = std::nullopt,
            .rule_preview = label,
        });
    }
    choices.append(AiApprovalChoice{
        .choice_id = QString(kAiApprovalChoiceAbort),
        .label = QString(kRejectLabel),
        .decision = QString(kAiApprovalDecisionAbort),
        .scope = QString(kAiApprovalScopeOnce),
        .accepts_feedback = true,
        .rule_preview = {},
    });
    return choices;
}

AiPermissionJudgement judgementFrom(const Step& step) {
    return AiPermissionJudgement{
        .verdict = step.verdict,
        .settled_by = step.settled_by,
        .choices = {},
        .reason = step.reason,
        .notice = step.notice,
        .catastrophic = step.catastrophic,
    };
}

/// The steps judge() runs: forbid, mode, catastrophic or uninspectable, sensitive package, policy,
/// lease (the read-class session rule follows them).
constexpr std::size_t kStepCount = 6;

/// The ask a card shows: the first specific one in step order (catastrophic, obfuscated, desktop
/// control, sensitive package), else the mode's own ask; nullptr when no step asks. A mode ask must
/// never hide a catastrophic step's own confirmation.
const Step* chosenAsk(const std::array<Step, kStepCount>& steps) {
    const Step* mode_ask = nullptr;
    for (const Step& step : steps) {
        if (step.verdict != Verdict::Ask) {
            continue;
        }
        if (step.settled_by != SettledBy::Mode) {
            return &step;
        }
        if (mode_ask == nullptr) {
            mode_ask = &step;
        }
    }
    return mode_ask;
}

QString normalizedName(const QString& name) {
    return name.trimmed().toLower();
}

std::optional<AiToolClass> gatewayClass(const QString& operation) {
    if (operation == QLatin1StringView("providers") ||
        operation == QLatin1StringView("provider_status") ||
        operation == QLatin1StringView("docs_query")) {
        return AiToolClass::Read;
    }
    if (operation == QLatin1StringView("win32_mcp_call")) {
        return AiToolClass::Edit;
    }
    // Any other gateway call runs an MCP server's tool: arbitrary code, judged like a command.
    return AiToolClass::Shell;
}

/// The tools whose class does not depend on the operation.
struct FixedClass {
    QLatin1StringView tool;
    AiToolClass tool_class{AiToolClass::Read};
};

constexpr std::array<FixedClass, 11> kFixedClasses{
    FixedClass{.tool = QLatin1StringView("run_powershell"), .tool_class = AiToolClass::Shell},
    FixedClass{.tool = QLatin1StringView("run_cmd"), .tool_class = AiToolClass::Shell},
    FixedClass{.tool = QLatin1StringView("run_process"), .tool_class = AiToolClass::Shell},
    FixedClass{.tool = QLatin1StringView("delegate_subagent"), .tool_class = AiToolClass::Spawn},
    FixedClass{.tool = QLatin1StringView("run_workflow"), .tool_class = AiToolClass::Spawn},
    FixedClass{.tool = QLatin1StringView("flow_step"), .tool_class = AiToolClass::Spawn},
    FixedClass{.tool = QLatin1StringView("download_file"), .tool_class = AiToolClass::Network},
    FixedClass{.tool = QLatin1StringView("web_fetch"), .tool_class = AiToolClass::Network},
    FixedClass{.tool = QLatin1StringView("take_screenshot"), .tool_class = AiToolClass::Read},
    FixedClass{.tool = QLatin1StringView("sak_session_search"), .tool_class = AiToolClass::Read},
    FixedClass{.tool = QLatin1StringView("sak_skill"), .tool_class = AiToolClass::Read},
};

std::optional<AiToolClass> packageClass(const QString& tool, const QString& operation) {
    if (isMutatingPackageOperation(operation)) {
        return AiToolClass::Edit;
    }
    if (tool == QLatin1StringView("sak_offline_downloader")) {
        return AiToolClass::Network;
    }
    return AiToolClass::Read;
}

}  // namespace

QString aiShippedBuiltInFlowManifestPin() {
    // Set by CMake from the shipped manifest's own bytes (SAK_BUILTIN_FLOW_MANIFEST), so the pin
    // can never drift from the file the app ships.
    return QStringLiteral(SAK_BUILTIN_FLOW_MANIFEST_SHA256).toLower();
}

bool AiPermissionEngine::provenanceHonored(const AiPermissionQuery& query,
                                           const AiPermissionSessionState& state) {
    const AiCommandProvenance& provenance = query.provenance;
    if (!provenance.built_in_pinned || state.built_in_flow_manifest_pin.isEmpty() ||
        query.command_text.isEmpty()) {
        return false;
    }
    if (provenance.manifest_sha256.compare(state.built_in_flow_manifest_pin, Qt::CaseInsensitive) !=
        0) {
        return false;
    }
    const QString command_sha256 = QString::fromLatin1(
        QCryptographicHash::hash(query.command_text.toUtf8(), QCryptographicHash::Sha256).toHex());
    return provenance.command_sha256.compare(command_sha256, Qt::CaseInsensitive) == 0;
}

namespace {

/// @p query as the judge reads it. For an honored pinned built-in step whose catastrophic gate
/// came only from the indirection classifier, the policy's escalation is lifted: the decision
/// the policy made before it escalated (allowed, with its lease) stands. Everything else is
/// judged as it came.
AiPermissionQuery withPinnedProvenance(const AiPermissionQuery& query,
                                       const AiPermissionSessionState& state) {
    if (!query.policy_decision.catastrophic_from_indirection_only ||
        !AiPermissionEngine::provenanceHonored(query, state)) {
        return query;
    }
    AiPermissionQuery lifted = query;
    lifted.policy_decision.catastrophic_change = false;
    lifted.policy_decision.catastrophic_from_indirection_only = false;
    lifted.policy_decision.allowed = true;
    return lifted;
}

}  // namespace

AiPermissionJudgement AiPermissionEngine::judge(const AiPermissionQuery& query,
                                                AiAccessMode mode,
                                                const AiPermissionSessionState& state) {
    const AiPermissionQuery judged = withPinnedProvenance(query, state);
    const std::array<Step, kStepCount> steps{
        forbidStep(judged),
        modeStep(judged, mode, state),
        inspectionStep(judged, mode, state),
        sensitivePackageStep(judged, mode),
        policyStep(judged),
        leaseStep(judged, state),
    };
    for (const Step& step : steps) {
        if (step.verdict == Verdict::Deny) {
            return judgementFrom(step);
        }
    }
    const Step* asked = chosenAsk(steps);
    if (asked == nullptr) {
        return judgementFrom(pass());
    }
    // The last step: a session rule answers only a read-class ask the mode alone raised, never a
    // catastrophic, obfuscated or sensitive one, and never a command's (D-C7).
    const bool session_rule_may_answer = judged.tool_class == AiToolClass::Read &&
                                         asked->settled_by == SettledBy::Mode;
    if (session_rule_may_answer &&
        state.read_session_rules.contains(sessionRuleKey(judged.tool_name, judged.rule_key))) {
        return judgementFrom(Step{
            .verdict = Verdict::Allow,
            .settled_by = SettledBy::SessionRule,
            .reason = {},
            .notice = {},
        });
    }
    AiPermissionJudgement judgement = judgementFrom(*asked);
    // D-C27: page script can send bridge messages, so these are answered only natively.
    judgement.high_stakes = judgement.catastrophic || judged.needs_elevation;
    judgement.choices = choicesFor(judged, session_rule_may_answer);
    return judgement;
}

QString AiPermissionEngine::sessionRuleKey(const QString& tool_name, const QString& rule_key) {
    const QString tool = normalizedName(tool_name);
    return rule_key.isEmpty() ? tool : tool + QChar(u'\0') + rule_key;
}

std::optional<AiToolClass> AiPermissionEngine::toolClassFor(const QString& tool_name,
                                                            const QString& operation) {
    const QString tool = normalizedName(tool_name);
    const QString op = normalizedName(operation);
    // The policy's own list of tools decides what exists; a tool it knows that this map does
    // not is refused too (the engine test walks every known tool).
    if (!isKnownLocalTool(tool)) {
        return std::nullopt;
    }
    for (const FixedClass& fixed : kFixedClasses) {
        if (tool == fixed.tool) {
            return fixed.tool_class;
        }
    }
    if (tool == QLatin1StringView("sak_package_manager") ||
        tool == QLatin1StringView("sak_offline_downloader")) {
        return packageClass(tool, op);
    }
    if (tool == QLatin1StringView("sak_provider_gateway")) {
        return gatewayClass(op);
    }
    if (tool == QLatin1StringView("sak_app_action")) {
        return op == QLatin1StringView("list") ? AiToolClass::Read : AiToolClass::Edit;
    }
    return std::nullopt;
}

}  // namespace sak::ai
