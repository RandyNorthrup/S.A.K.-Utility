// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/ai_prompt_assembler.h"
#include "sak/ai/ai_tool_policy.h"

#include <QList>
#include <QSet>
#include <QString>

#include <cstdint>
#include <optional>

/// @file ai_permission_engine.h
/// @brief The AI harness's one permission judge: a pure function from a tool call, the access
/// mode and the session's state to allow, ask or deny. It replaces only the deciding. Its inputs
/// are S.A.K.'s existing classifiers, unchanged: the tool policy's decision
/// (@ref AiToolPolicyDecision, with catastrophic_change), the command guard's hard block and
/// sensitive-package reason (@ref AiCommandToolPlan), the obfuscation classifier, and leases.
///
/// The steps run in a fixed order: forbid, mode, catastrophic or uninspectable (an obfuscated
/// command, a tool that drives other apps), sensitive package, policy, lease, then the read-class
/// session rule. Each step may deny, ask or pass. The verdict is the first deny in that order; else
/// the first specific ask (catastrophic, obfuscated, desktop control, sensitive package); else the
/// mode's own ask; else allow. A deny is therefore never hidden behind a
/// question (the reference's order has no deny after an ask, so this is the same rule), and the
/// mode's plain ask never hides a catastrophic step's own confirmation.
///
/// The modes are S.A.K.'s three:
///   - Chat and Research: read, network and spawn classes follow the policy; edit and shell are
///     refused ("Local execution disabled"), as the command path refuses them today.
///   - Assisted: asks before every edit- and shell-class call. A command never gets an "allow for
///     this session" choice (D-C7). A catastrophic call asks with its own confirmation; an
///     obfuscated command and a desktop-input or clipboard tool ask with their own notes.
///   - Unattended (D-C6): never asks. Refused, each with its own tool error and a one-line notice:
///     a catastrophic call (@ref kAiUnattendedCatastrophicRefusal), a command whose content cannot
///     be inspected (@ref kAiUnattendedUninspectableRefusal, owner ruling F2), and a desktop-input
///     or clipboard tool (@ref kAiUnattendedDesktopControlRefusal, owner ruling F4). Hard denials
///     (the guard's block, the policy, a lease that cannot be had) still deny. Everything else is
///     allowed.
///
/// Read-class tools follow the policy and never ask. A session rule is honoured only for a
/// read-class tool whose ask came from the mode alone.

namespace sak::ai {

/// What a tool does, for the mode's verdict. Each S.A.K. tool family maps to one
/// (@ref AiPermissionEngine::toolClassFor).
enum class AiToolClass : std::uint8_t {
    Read,     ///< Reads the PC or the session; changes nothing.
    Edit,     ///< Changes the PC through an S.A.K. operation (packages, app actions, installs).
    Shell,    ///< Runs a command line or arbitrary code (commands, MCP server tools).
    Network,  ///< Fetches from the network into the session (downloads, searches).
    Spawn,    ///< Starts work that is judged on its own (a subagent, a workflow's phases).
};

enum class AiPermissionVerdict : std::uint8_t {
    Allow,
    Ask,
    Deny,
};

/// The step that settled a verdict.
enum class AiPermissionSettledBy : std::uint8_t {
    Mode,
    Forbid,
    ModeDeny,
    UnattendedUnconfirmed,
    Catastrophic,
    UnattendedCatastrophic,
    Obfuscated,
    UnattendedObfuscated,
    DesktopControl,
    UnattendedDesktopControl,
    SensitivePackage,
    Policy,
    Lease,
    SessionRule,
};

/// Where a command comes from, for the one step that may trust it: a step of the built-in
/// workflows the app ships, pinned by the manifest's SHA-256. The Workflows engine sets it in its
/// prepare() only when the step's command text matches the shipped manifest byte for byte. A
/// model's, a user's or a converted command never carries it, and the engine honors it only when
/// the manifest hash equals the shipped pin and the command text hashes to the pinned command
/// (AiPermissionEngine::provenanceHonored). It lifts only what the indirection classifier
/// raised for a pinned built-in step's `& $tool`: the uninspectable-command step, and the
/// policy's catastrophic escalation when that came from indirection alone
/// (AiToolPolicyDecision::catastrophic_from_indirection_only). Catastrophic text keeps its
/// gate, and every other step applies unchanged.
struct AiCommandProvenance {
    bool built_in_pinned{false};
    /// The SHA-256 (hex) of the built-in workflow manifest the step was matched against.
    QString manifest_sha256;
    /// The SHA-256 (hex) of the step's command text as that manifest pins it.
    QString command_sha256;
};

/// One tool call as the engine judges it: the classifiers' outputs, never the raw arguments.
struct AiPermissionQuery {
    QString tool_name;
    AiToolClass tool_class{AiToolClass::Shell};
    /// What a session rule matches together with the tool name (a host, a path). Empty: the tool.
    QString rule_key;
    /// The tool policy's decision for this call (evaluateToolPolicy, or the command plan's).
    AiToolPolicyDecision policy_decision;
    /// The command guard's hard block (AiCommandToolPlan::guard_block_error).
    QString guard_block_error;
    /// The sensitive-package guard's reason to ask (AiCommandToolPlan::guard_approval_reason).
    QString guard_approval_reason;
    /// commandLooksObfuscated() on the command preview: encoded, or downloaded and then run, so
    /// what it does cannot be inspected.
    bool obfuscated{false};
    /// The call types, clicks or writes the clipboard in another app: the Win32 MCP plan's
    /// requires_confirmation (desktop input, clipboard writes).
    bool desktop_control{false};
    /// The call runs with administrator rights while S.A.K. is not elevated, so it leads to a UAC
    /// prompt (AiToolCallRequest::requires_admin without host_elevated).
    bool needs_elevation{false};
    /// The command text the obfuscation classifier read, for the provenance check only.
    QString command_text;
    /// Set only for a pinned built-in workflow step (see AiCommandProvenance).
    AiCommandProvenance provenance;
};

/// What the engine reads from the session beyond the mode.
struct AiPermissionSessionState {
    /// Unattended's one up-front danger confirmation was accepted for this session (D-C6). The
    /// Unattended session object owns it; without it, Unattended runs nothing.
    bool unattended_confirmed{false};
    /// A lease manager is wired to serialize mutations; a call that needs a lease is refused
    /// without one.
    bool lease_manager_available{false};
    /// The session rules the user chose on a card: @ref AiPermissionEngine::sessionRuleKey values,
    /// for read-class tools only.
    QSet<QString> read_session_rules;
    /// The SHA-256 (hex) of the built-in workflow manifest this build ships
    /// (aiShippedBuiltInFlowManifestPin()); empty: no built-in provenance is honored.
    QString built_in_flow_manifest_pin;
};

/// The SHA-256 (hex, lower case) of the built-in workflow manifest compiled into this build, or
/// empty when the build ships none. The session copies it into AiPermissionSessionState.
[[nodiscard]] QString aiShippedBuiltInFlowManifestPin();

struct AiPermissionJudgement {
    AiPermissionVerdict verdict{AiPermissionVerdict::Deny};
    AiPermissionSettledBy settled_by{AiPermissionSettledBy::Mode};
    /// The choices a card offers; empty unless the verdict is ask.
    QList<AiApprovalChoice> choices;
    /// A deny's tool error, or an ask's note for the card; empty for a plain allow.
    QString reason;
    /// A one-line chat notice that goes with a refusal the user must see.
    QString notice;
    /// The call is catastrophic: a card asks with its own confirmation, and an approval of it is
    /// the explicit human confirmation the policy requires (AiToolCallRequest::human_confirmed).
    bool catastrophic{false};
    /// An ask only a host-owned native dialog may answer, never the web chat (D-C27): a
    /// catastrophic step's confirmation, or a call that leads to a UAC prompt.
    bool high_stakes{false};
};

/// The tool error a catastrophic call gets in Unattended (owner ruling D-C6, L4c U1 text).
inline constexpr QLatin1StringView kAiUnattendedCatastrophicRefusal{
    "refused in Unattended; switch to Assisted to run this"};
/// The tool error a command whose content cannot be inspected gets in Unattended (owner, F2).
inline constexpr QLatin1StringView kAiUnattendedUninspectableRefusal{
    "refused in Unattended: its content cannot be inspected; switch to Assisted to run this"};
/// The tool error a desktop-input or clipboard tool gets in Unattended (owner, F4).
inline constexpr QLatin1StringView kAiUnattendedDesktopControlRefusal{
    "refused in Unattended: it drives another app or the clipboard; switch to Assisted to run "
    "this"};

/// The approval choice vocabulary (choice ids, decisions and scopes on the wire).
inline constexpr QLatin1StringView kAiApprovalChoiceAllowOnce{"allow_once"};
inline constexpr QLatin1StringView kAiApprovalChoiceAllowSession{"allow_session"};
inline constexpr QLatin1StringView kAiApprovalChoiceAbort{"abort"};
inline constexpr QLatin1StringView kAiApprovalDecisionApproved{"approved"};
inline constexpr QLatin1StringView kAiApprovalDecisionSessionRule{"approvedPolicyAmendment"};
inline constexpr QLatin1StringView kAiApprovalDecisionAbort{"abort"};
inline constexpr QLatin1StringView kAiApprovalScopeOnce{"once"};
inline constexpr QLatin1StringView kAiApprovalScopeSession{"session"};

class AiPermissionEngine {
public:
    /// The verdict on one call under @p mode and @p state. Pure: same inputs, same judgement.
    [[nodiscard]] static AiPermissionJudgement judge(const AiPermissionQuery& query,
                                                     AiAccessMode mode,
                                                     const AiPermissionSessionState& state);

    /// The key a session rule is stored under: the tool name, plus the rule key when there is one.
    [[nodiscard]] static QString sessionRuleKey(const QString& tool_name, const QString& rule_key);

    /// True when @p query's built-in provenance holds: it claims a pinned built-in step, its
    /// manifest hash equals @p state's shipped pin (non-empty), and its command text hashes to
    /// the pinned command hash. Anything else is no provenance at all.
    [[nodiscard]] static bool provenanceHonored(const AiPermissionQuery& query,
                                                const AiPermissionSessionState& state);

    /// The class of one S.A.K. tool call; nullopt for a tool S.A.K. does not have (refuse it).
    [[nodiscard]] static std::optional<AiToolClass> toolClassFor(const QString& tool_name,
                                                                 const QString& operation);
};

}  // namespace sak::ai
