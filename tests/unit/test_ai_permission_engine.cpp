// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// AiPermissionEngine, the harness's one pure permission judge: a table across every access mode,
// tool class and classifier flag, the fixed step order, the Unattended ruling (never ask;
// catastrophic refused with its exact text), Assisted's ask-before-every-command with no
// "always" choice, and the class of every S.A.K. tool.

#include "sak/ai/approval/ai_permission_engine.h"

#include <QCryptographicHash>
#include <QSet>
#include <QtTest/QtTest>

#include <array>
#include <iterator>

using namespace sak::ai;

namespace {

using Verdict = AiPermissionVerdict;
using SettledBy = AiPermissionSettledBy;

constexpr std::array<AiToolClass, 5> kClasses{AiToolClass::Read,
                                              AiToolClass::Edit,
                                              AiToolClass::Shell,
                                              AiToolClass::Network,
                                              AiToolClass::Spawn};

enum class Flag {
    None,
    Catastrophic,
    Obfuscated,
    SensitivePackage,
    LeaseWithoutManager,
    LeaseWithManager,
    PolicyDeny,
    Forbid,
    SessionRule,
    DesktopControl,
};

constexpr std::array<Flag, 10> kFlags{Flag::None,
                                      Flag::Catastrophic,
                                      Flag::Obfuscated,
                                      Flag::SensitivePackage,
                                      Flag::LeaseWithoutManager,
                                      Flag::LeaseWithManager,
                                      Flag::PolicyDeny,
                                      Flag::Forbid,
                                      Flag::SessionRule,
                                      Flag::DesktopControl};

/// The modes, with Unattended both confirmed and not.
struct ModeCase {
    AiAccessMode mode;
    bool unattended_confirmed;
    const char* name;
};

constexpr std::array<ModeCase, 5> kModes{{
    {AiAccessMode::Invalid, false, "invalid"},
    {AiAccessMode::ChatAndResearch, false, "chat"},
    {AiAccessMode::AssistedFullAccess, false, "assisted"},
    {AiAccessMode::UnattendedFullAccess, true, "unattended"},
    {AiAccessMode::UnattendedFullAccess, false, "unattended-unconfirmed"},
}};

const QString kTool = QStringLiteral("run_powershell");

/// The flags a classifier other than the policy sets on the query.
void applyClassifierFlag(AiPermissionQuery& query, Flag flag) {
    switch (flag) {
    case Flag::Obfuscated:
        query.obfuscated = true;
        break;
    case Flag::DesktopControl:
        query.desktop_control = true;
        break;
    case Flag::SensitivePackage:
        query.guard_approval_reason = QStringLiteral("Installs a package from outside the list");
        break;
    case Flag::Forbid:
        query.guard_block_error = QStringLiteral("Command guard refused this command line");
        break;
    default:
        break;
    }
}

AiPermissionQuery queryFor(AiToolClass tool_class, Flag flag) {
    AiPermissionQuery query;
    query.tool_name = kTool;
    query.tool_class = tool_class;
    query.policy_decision.allowed = true;
    switch (flag) {
    case Flag::Catastrophic:
        // What evaluateToolPolicy returns for a catastrophic step before a human confirmed it.
        query.policy_decision.allowed = false;
        query.policy_decision.catastrophic_change = true;
        query.policy_decision.requires_lease = true;
        query.policy_decision.reason = QStringLiteral(
            "Catastrophic operation blocked: an explicit human confirmation is "
            "required");
        break;
    case Flag::LeaseWithoutManager:
    case Flag::LeaseWithManager:
        query.policy_decision.requires_lease = true;
        break;
    case Flag::PolicyDeny:
        query.policy_decision.allowed = false;
        query.policy_decision.reason = QStringLiteral("Read-only policy refuses changes");
        break;
    default:
        applyClassifierFlag(query, flag);
        break;
    }
    return query;
}

AiPermissionSessionState stateFor(const ModeCase& mode, Flag flag) {
    AiPermissionSessionState state;
    state.unattended_confirmed = mode.unattended_confirmed;
    state.lease_manager_available = flag != Flag::LeaseWithoutManager;
    if (flag == Flag::SessionRule) {
        state.read_session_rules.insert(AiPermissionEngine::sessionRuleKey(kTool, QString()));
    }
    return state;
}

bool changesThePc(AiToolClass tool_class) {
    return tool_class == AiToolClass::Edit || tool_class == AiToolClass::Shell;
}

bool offersSessionChoice(const AiPermissionJudgement& judgement) {
    for (const AiApprovalChoice& choice : judgement.choices) {
        if (choice.choice_id == kAiApprovalChoiceAllowSession) {
            return true;
        }
    }
    return false;
}

QString caseName(const ModeCase& mode, AiToolClass tool_class, Flag flag) {
    return QStringLiteral("%1/class %2/flag %3")
        .arg(QString::fromLatin1(mode.name))
        .arg(static_cast<int>(tool_class))
        .arg(static_cast<int>(flag));
}

/// One row of the explicit table.
struct Row {
    ModeCase mode;
    AiToolClass tool_class;
    Flag flag;
    Verdict verdict;
    SettledBy settled_by;
};

constexpr ModeCase kChat = kModes[1];
constexpr ModeCase kAssisted = kModes[2];
constexpr ModeCase kUnattended = kModes[3];
constexpr ModeCase kUnconfirmed = kModes[4];
constexpr ModeCase kInvalid = kModes[0];

constexpr std::array<Row, 42> kRows{{
    // Chat and Research: what changes the PC is refused; the rest follows the policy.
    {kChat, AiToolClass::Shell, Flag::None, Verdict::Deny, SettledBy::ModeDeny},
    {kChat, AiToolClass::Edit, Flag::None, Verdict::Deny, SettledBy::ModeDeny},
    {kChat, AiToolClass::Read, Flag::None, Verdict::Allow, SettledBy::Mode},
    {kChat, AiToolClass::Network, Flag::None, Verdict::Allow, SettledBy::Mode},
    {kChat, AiToolClass::Spawn, Flag::None, Verdict::Allow, SettledBy::Mode},
    {kChat, AiToolClass::Read, Flag::PolicyDeny, Verdict::Deny, SettledBy::Policy},
    {kChat, AiToolClass::Shell, Flag::SensitivePackage, Verdict::Deny, SettledBy::ModeDeny},
    {kChat, AiToolClass::Shell, Flag::Forbid, Verdict::Deny, SettledBy::Forbid},
    // Assisted: asks before every command-class call; catastrophic asks with its own confirm.
    {kAssisted, AiToolClass::Shell, Flag::None, Verdict::Ask, SettledBy::Mode},
    {kAssisted, AiToolClass::Edit, Flag::None, Verdict::Ask, SettledBy::Mode},
    {kAssisted, AiToolClass::Read, Flag::None, Verdict::Allow, SettledBy::Mode},
    {kAssisted, AiToolClass::Network, Flag::None, Verdict::Allow, SettledBy::Mode},
    {kAssisted, AiToolClass::Spawn, Flag::None, Verdict::Allow, SettledBy::Mode},
    {kAssisted, AiToolClass::Shell, Flag::Catastrophic, Verdict::Ask, SettledBy::Catastrophic},
    {kAssisted, AiToolClass::Read, Flag::Catastrophic, Verdict::Ask, SettledBy::Catastrophic},
    {kAssisted, AiToolClass::Shell, Flag::Obfuscated, Verdict::Ask, SettledBy::Obfuscated},
    {kAssisted,
     AiToolClass::Shell,
     Flag::SensitivePackage,
     Verdict::Ask,
     SettledBy::SensitivePackage},
    {kAssisted, AiToolClass::Shell, Flag::PolicyDeny, Verdict::Deny, SettledBy::Policy},
    {kAssisted, AiToolClass::Shell, Flag::LeaseWithoutManager, Verdict::Deny, SettledBy::Lease},
    {kAssisted, AiToolClass::Shell, Flag::LeaseWithManager, Verdict::Ask, SettledBy::Mode},
    {kAssisted, AiToolClass::Shell, Flag::Forbid, Verdict::Deny, SettledBy::Forbid},
    {kAssisted, AiToolClass::Shell, Flag::SessionRule, Verdict::Ask, SettledBy::Mode},
    // Unattended (D-C6): never asks; catastrophic refused; hard denials still deny.
    {kUnattended, AiToolClass::Shell, Flag::None, Verdict::Allow, SettledBy::Mode},
    {kUnattended, AiToolClass::Edit, Flag::None, Verdict::Allow, SettledBy::Mode},
    {kUnattended,
     AiToolClass::Shell,
     Flag::Catastrophic,
     Verdict::Deny,
     SettledBy::UnattendedCatastrophic},
    {kUnattended,
     AiToolClass::Edit,
     Flag::Catastrophic,
     Verdict::Deny,
     SettledBy::UnattendedCatastrophic},
    // Owner rulings F2 and F4: what cannot be inspected, and what drives other apps, is refused.
    {kUnattended,
     AiToolClass::Shell,
     Flag::Obfuscated,
     Verdict::Deny,
     SettledBy::UnattendedObfuscated},
    {kUnattended,
     AiToolClass::Edit,
     Flag::Obfuscated,
     Verdict::Deny,
     SettledBy::UnattendedObfuscated},
    {kUnattended, AiToolClass::Read, Flag::Obfuscated, Verdict::Allow, SettledBy::Mode},
    {kUnattended,
     AiToolClass::Edit,
     Flag::DesktopControl,
     Verdict::Deny,
     SettledBy::UnattendedDesktopControl},
    {kUnattended,
     AiToolClass::Shell,
     Flag::DesktopControl,
     Verdict::Deny,
     SettledBy::UnattendedDesktopControl},
    {kUnattended, AiToolClass::Read, Flag::DesktopControl, Verdict::Allow, SettledBy::Mode},
    {kAssisted, AiToolClass::Edit, Flag::DesktopControl, Verdict::Ask, SettledBy::DesktopControl},
    {kAssisted, AiToolClass::Edit, Flag::Obfuscated, Verdict::Ask, SettledBy::Obfuscated},
    {kChat, AiToolClass::Edit, Flag::DesktopControl, Verdict::Deny, SettledBy::ModeDeny},
    {kUnattended, AiToolClass::Shell, Flag::SensitivePackage, Verdict::Allow, SettledBy::Mode},
    {kUnattended, AiToolClass::Shell, Flag::PolicyDeny, Verdict::Deny, SettledBy::Policy},
    {kUnattended, AiToolClass::Shell, Flag::LeaseWithoutManager, Verdict::Deny, SettledBy::Lease},
    {kUnattended, AiToolClass::Shell, Flag::Forbid, Verdict::Deny, SettledBy::Forbid},
    // Unattended without its session confirmation runs nothing.
    {kUnconfirmed, AiToolClass::Read, Flag::None, Verdict::Deny, SettledBy::UnattendedUnconfirmed},
    {kUnconfirmed, AiToolClass::Shell, Flag::None, Verdict::Deny, SettledBy::UnattendedUnconfirmed},
    {kInvalid, AiToolClass::Read, Flag::None, Verdict::Deny, SettledBy::ModeDeny},
}};

AiPermissionJudgement judgeCase(const ModeCase& mode, AiToolClass tool_class, Flag flag) {
    return AiPermissionEngine::judge(queryFor(tool_class, flag), mode.mode, stateFor(mode, flag));
}

}  // namespace

class AiPermissionEngineTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void explicitTable();
    void everyCaseHoldsTheModeRules();
    void unattendedNeverAsks();
    void unattendedRefusesCatastrophicWithTheExactText();
    void unattendedRefusesUninspectableCommands();
    void unattendedRefusesDesktopControl();
    void unattendedRefusalTextsAreDistinct();
    void highStakesAsksAreMarked();
    void assistedAsksBeforeEveryCommandWithoutAlways();
    void assistedCatastrophicAsksWithItsOwnConfirm();
    void readClassNeverAsks();
    void hardDenialsWinEverywhere();
    void denyIsNeverHiddenBehindAnAsk();
    void earlierAskChoosesTheCard();
    void sessionRuleNeverAnswersACommand();
    void judgeIsPure();
    void everySakToolHasAClass();
    void operationsChooseTheClass();
    void unknownToolHasNoClass();
    void pinnedBuiltInIndirectionPassesTheInspectionStep();
    void indirectionWithoutProvenanceIsFlagged();
    void provenanceForAChangedCommandIsFlagged();
    void provenanceForAnotherManifestIsFlagged();
    void pinnedCatastrophicStepIsStillRefused();
    void pinnedBuiltInStepPassesWithTheRealPolicyDecision();
};

void AiPermissionEngineTests::explicitTable() {
    for (const Row& row : kRows) {
        const AiPermissionJudgement judgement = judgeCase(row.mode, row.tool_class, row.flag);
        const QString name = caseName(row.mode, row.tool_class, row.flag);
        QVERIFY2(judgement.verdict == row.verdict, qPrintable(name));
        QVERIFY2(judgement.settled_by == row.settled_by, qPrintable(name));
        QVERIFY2((judgement.verdict == Verdict::Ask) == !judgement.choices.isEmpty(),
                 qPrintable(name));
    }
}

void AiPermissionEngineTests::everyCaseHoldsTheModeRules() {
    for (const ModeCase& mode : kModes) {
        for (const AiToolClass tool_class : kClasses) {
            for (const Flag flag : kFlags) {
                const AiPermissionJudgement judgement = judgeCase(mode, tool_class, flag);
                const QString name = caseName(mode, tool_class, flag);
                if (mode.mode == AiAccessMode::Invalid ||
                    (mode.mode == AiAccessMode::UnattendedFullAccess &&
                     !mode.unattended_confirmed)) {
                    QVERIFY2(judgement.verdict == Verdict::Deny, qPrintable(name));
                }
                if (mode.mode == AiAccessMode::ChatAndResearch && changesThePc(tool_class)) {
                    QVERIFY2(judgement.verdict == Verdict::Deny, qPrintable(name));
                }
                if (judgement.verdict == Verdict::Deny) {
                    QVERIFY2(!judgement.reason.isEmpty(), qPrintable(name));
                }
            }
        }
    }
}

void AiPermissionEngineTests::unattendedNeverAsks() {
    for (const AiToolClass tool_class : kClasses) {
        for (const Flag flag : kFlags) {
            const AiPermissionJudgement judgement = judgeCase(kUnattended, tool_class, flag);
            QVERIFY2(judgement.verdict != Verdict::Ask,
                     qPrintable(caseName(kUnattended, tool_class, flag)));
            QVERIFY(judgement.choices.isEmpty());
        }
    }
}

void AiPermissionEngineTests::unattendedRefusesCatastrophicWithTheExactText() {
    for (const AiToolClass tool_class : kClasses) {
        const AiPermissionJudgement judgement =
            judgeCase(kUnattended, tool_class, Flag::Catastrophic);
        QCOMPARE(judgement.verdict, Verdict::Deny);
        QCOMPARE(judgement.reason,
                 QStringLiteral("refused in Unattended; switch to Assisted to run this"));
        QVERIFY(judgement.notice.contains(kTool));
        QVERIFY(!judgement.notice.contains(QLatin1Char('\n')));
        QVERIFY(judgement.catastrophic);
    }
}

void AiPermissionEngineTests::unattendedRefusesUninspectableCommands() {
    for (const AiToolClass tool_class : {AiToolClass::Shell, AiToolClass::Edit}) {
        const AiPermissionJudgement judgement =
            judgeCase(kUnattended, tool_class, Flag::Obfuscated);
        QCOMPARE(judgement.verdict, Verdict::Deny);
        QCOMPARE(judgement.settled_by, SettledBy::UnattendedObfuscated);
        QCOMPARE(judgement.reason,
                 QStringLiteral("refused in Unattended: its content cannot be inspected; switch "
                                "to Assisted to run this"));
        QVERIFY(judgement.notice.contains(kTool));
        QVERIFY(!judgement.notice.contains(QLatin1Char('\n')));
        QVERIFY(!judgement.catastrophic);
    }
}

void AiPermissionEngineTests::unattendedRefusesDesktopControl() {
    for (const AiToolClass tool_class : {AiToolClass::Shell, AiToolClass::Edit}) {
        const AiPermissionJudgement judgement =
            judgeCase(kUnattended, tool_class, Flag::DesktopControl);
        QCOMPARE(judgement.verdict, Verdict::Deny);
        QCOMPARE(judgement.settled_by, SettledBy::UnattendedDesktopControl);
        QCOMPARE(judgement.reason,
                 QStringLiteral("refused in Unattended: it drives another app or the clipboard; "
                                "switch to Assisted to run this"));
        QVERIFY(judgement.notice.contains(kTool));
        QVERIFY(!judgement.notice.contains(QLatin1Char('\n')));
    }
    // Assisted keeps confirming it, with its own note.
    const AiPermissionJudgement assisted =
        judgeCase(kAssisted, AiToolClass::Edit, Flag::DesktopControl);
    QCOMPARE(assisted.verdict, Verdict::Ask);
    QCOMPARE(assisted.settled_by, SettledBy::DesktopControl);
    QVERIFY(!assisted.reason.isEmpty());
}

void AiPermissionEngineTests::unattendedRefusalTextsAreDistinct() {
    const QString texts[] = {
        judgeCase(kUnattended, AiToolClass::Shell, Flag::Catastrophic).reason,
        judgeCase(kUnattended, AiToolClass::Shell, Flag::Obfuscated).reason,
        judgeCase(kUnattended, AiToolClass::Edit, Flag::DesktopControl).reason,
    };
    const QString notices[] = {
        judgeCase(kUnattended, AiToolClass::Shell, Flag::Catastrophic).notice,
        judgeCase(kUnattended, AiToolClass::Shell, Flag::Obfuscated).notice,
        judgeCase(kUnattended, AiToolClass::Edit, Flag::DesktopControl).notice,
    };
    QCOMPARE(QSet<QString>(std::begin(texts), std::end(texts)).size(), 3);
    QCOMPARE(QSet<QString>(std::begin(notices), std::end(notices)).size(), 3);
}

void AiPermissionEngineTests::highStakesAsksAreMarked() {
    // D-C27: a catastrophic confirmation and a UAC-bound call are native-only questions.
    QVERIFY(judgeCase(kAssisted, AiToolClass::Shell, Flag::Catastrophic).high_stakes);
    QVERIFY(!judgeCase(kAssisted, AiToolClass::Shell, Flag::None).high_stakes);
    QVERIFY(!judgeCase(kAssisted, AiToolClass::Shell, Flag::Obfuscated).high_stakes);
    AiPermissionQuery query = queryFor(AiToolClass::Shell, Flag::None);
    query.needs_elevation = true;
    AiPermissionSessionState state;
    state.lease_manager_available = true;
    state.unattended_confirmed = true;
    const AiPermissionJudgement assisted =
        AiPermissionEngine::judge(query, AiAccessMode::AssistedFullAccess, state);
    QCOMPARE(assisted.verdict, Verdict::Ask);
    QVERIFY(assisted.high_stakes);
    // Unattended asks nothing, so nothing there is a question at all.
    const AiPermissionJudgement unattended =
        AiPermissionEngine::judge(query, AiAccessMode::UnattendedFullAccess, state);
    QCOMPARE(unattended.verdict, Verdict::Allow);
    QVERIFY(!unattended.high_stakes);
}

void AiPermissionEngineTests::assistedAsksBeforeEveryCommandWithoutAlways() {
    for (const AiToolClass tool_class : {AiToolClass::Shell, AiToolClass::Edit}) {
        for (const Flag flag : kFlags) {
            const AiPermissionJudgement judgement = judgeCase(kAssisted, tool_class, flag);
            const QString name = caseName(kAssisted, tool_class, flag);
            if (judgement.verdict == Verdict::Deny) {
                continue;  // a hard denial, checked elsewhere
            }
            QVERIFY2(judgement.verdict == Verdict::Ask, qPrintable(name));
            QVERIFY2(!offersSessionChoice(judgement), qPrintable(name));
            QCOMPARE(judgement.choices.constFirst().choice_id, QString(kAiApprovalChoiceAllowOnce));
            QCOMPARE(judgement.choices.constLast().choice_id, QString(kAiApprovalChoiceAbort));
        }
    }
}

void AiPermissionEngineTests::assistedCatastrophicAsksWithItsOwnConfirm() {
    const AiPermissionJudgement judgement =
        judgeCase(kAssisted, AiToolClass::Shell, Flag::Catastrophic);
    QCOMPARE(judgement.verdict, Verdict::Ask);
    QVERIFY(judgement.catastrophic);
    QVERIFY(!judgement.reason.isEmpty());
    QVERIFY(!offersSessionChoice(judgement));
    // In Chat the same step is refused outright.
    QCOMPARE(judgeCase(kChat, AiToolClass::Shell, Flag::Catastrophic).verdict, Verdict::Deny);
}

void AiPermissionEngineTests::readClassNeverAsks() {
    for (const ModeCase& mode : kModes) {
        for (const Flag flag : {Flag::None,
                                Flag::SessionRule,
                                Flag::DesktopControl,
                                Flag::Obfuscated,
                                Flag::SensitivePackage,
                                Flag::LeaseWithManager}) {
            const AiPermissionJudgement judgement = judgeCase(mode, AiToolClass::Read, flag);
            QVERIFY2(judgement.verdict != Verdict::Ask,
                     qPrintable(caseName(mode, AiToolClass::Read, flag)));
        }
    }
}

void AiPermissionEngineTests::hardDenialsWinEverywhere() {
    for (const ModeCase& mode : kModes) {
        for (const AiToolClass tool_class : kClasses) {
            const AiPermissionJudgement forbid = judgeCase(mode, tool_class, Flag::Forbid);
            QCOMPARE(forbid.verdict, Verdict::Deny);
            if (mode.mode != AiAccessMode::Invalid) {
                QCOMPARE(forbid.settled_by, SettledBy::Forbid);
                QCOMPARE(forbid.reason, QStringLiteral("Command guard refused this command line"));
            }
            QCOMPARE(judgeCase(mode, tool_class, Flag::PolicyDeny).verdict, Verdict::Deny);
            QCOMPARE(judgeCase(mode, tool_class, Flag::LeaseWithoutManager).verdict, Verdict::Deny);
        }
    }
}

void AiPermissionEngineTests::denyIsNeverHiddenBehindAnAsk() {
    // A sensitive package command the policy refuses is refused, not asked about (today's
    // command path checks the policy before the sensitive-package guard).
    AiPermissionQuery query = queryFor(AiToolClass::Shell, Flag::SensitivePackage);
    query.policy_decision.allowed = false;
    query.policy_decision.reason = QStringLiteral("Package tools are off");
    AiPermissionSessionState state;
    state.lease_manager_available = true;
    const AiPermissionJudgement judgement =
        AiPermissionEngine::judge(query, AiAccessMode::AssistedFullAccess, state);
    QCOMPARE(judgement.verdict, Verdict::Deny);
    QCOMPARE(judgement.settled_by, SettledBy::Policy);
    QCOMPARE(judgement.reason, QStringLiteral("Package tools are off"));
}

void AiPermissionEngineTests::earlierAskChoosesTheCard() {
    AiPermissionQuery query = queryFor(AiToolClass::Shell, Flag::Catastrophic);
    query.guard_approval_reason = QStringLiteral("sensitive");
    query.obfuscated = true;
    AiPermissionSessionState state;
    state.lease_manager_available = true;
    const AiPermissionJudgement judgement =
        AiPermissionEngine::judge(query, AiAccessMode::AssistedFullAccess, state);
    QCOMPARE(judgement.settled_by, SettledBy::Catastrophic);
    query.policy_decision = AiToolPolicyDecision{.allowed = true, .reason = {}};
    QCOMPARE(AiPermissionEngine::judge(query, AiAccessMode::AssistedFullAccess, state).settled_by,
             SettledBy::Obfuscated);
    query.desktop_control = true;
    QCOMPARE(AiPermissionEngine::judge(query, AiAccessMode::AssistedFullAccess, state).settled_by,
             SettledBy::Obfuscated);
    query.obfuscated = false;
    QCOMPARE(AiPermissionEngine::judge(query, AiAccessMode::AssistedFullAccess, state).settled_by,
             SettledBy::DesktopControl);
}

void AiPermissionEngineTests::sessionRuleNeverAnswersACommand() {
    // Even a rule for the exact command in the session state never lets a command run without
    // its card (D-C7), and no card offers one.
    AiPermissionQuery query = queryFor(AiToolClass::Shell, Flag::None);
    query.rule_key = QStringLiteral("Get-Date");
    AiPermissionSessionState state;
    state.lease_manager_available = true;
    state.read_session_rules.insert(AiPermissionEngine::sessionRuleKey(kTool, query.rule_key));
    state.read_session_rules.insert(AiPermissionEngine::sessionRuleKey(kTool, QString()));
    const AiPermissionJudgement judgement =
        AiPermissionEngine::judge(query, AiAccessMode::AssistedFullAccess, state);
    QCOMPARE(judgement.verdict, Verdict::Ask);
    QVERIFY(!offersSessionChoice(judgement));
    QVERIFY(AiPermissionEngine::sessionRuleKey(QStringLiteral(" Run_PowerShell "), QString()) ==
            AiPermissionEngine::sessionRuleKey(kTool, QString()));
    QVERIFY(AiPermissionEngine::sessionRuleKey(kTool, QStringLiteral("a")) !=
            AiPermissionEngine::sessionRuleKey(kTool, QStringLiteral("b")));
}

void AiPermissionEngineTests::judgeIsPure() {
    for (const Row& row : kRows) {
        const AiPermissionJudgement first = judgeCase(row.mode, row.tool_class, row.flag);
        const AiPermissionJudgement second = judgeCase(row.mode, row.tool_class, row.flag);
        QVERIFY(first.verdict == second.verdict && first.settled_by == second.settled_by &&
                first.choices == second.choices && first.reason == second.reason);
    }
}

void AiPermissionEngineTests::everySakToolHasAClass() {
    const char* const tools[] = {"run_powershell",
                                 "run_cmd",
                                 "run_process",
                                 "take_screenshot",
                                 "download_file",
                                 "web_fetch",
                                 "sak_package_manager",
                                 "sak_offline_downloader",
                                 "sak_provider_gateway",
                                 "sak_session_search",
                                 "sak_skill",
                                 "delegate_subagent",
                                 "run_workflow",
                                 "flow_step",
                                 "sak_app_action"};
    for (const char* tool : tools) {
        QVERIFY2(isKnownLocalTool(QString::fromLatin1(tool)), tool);
        QVERIFY2(AiPermissionEngine::toolClassFor(QString::fromLatin1(tool), QString()).has_value(),
                 tool);
    }
}

void AiPermissionEngineTests::operationsChooseTheClass() {
    const struct {
        const char* tool;
        const char* operation;
        AiToolClass expected;
    } cases[] = {
        {"run_cmd", "", AiToolClass::Shell},
        {" RUN_PowerShell ", "", AiToolClass::Shell},
        {"delegate_subagent", "", AiToolClass::Spawn},
        {"run_workflow", "", AiToolClass::Spawn},
        {"flow_step", "step", AiToolClass::Spawn},
        {"download_file", "", AiToolClass::Network},
        {"web_fetch", "fetch", AiToolClass::Network},
        {"take_screenshot", "", AiToolClass::Read},
        {"sak_package_manager", "search", AiToolClass::Read},
        {"sak_package_manager", "install", AiToolClass::Edit},
        {"sak_offline_downloader", "direct_download", AiToolClass::Network},
        {"sak_offline_downloader", "install_bundle", AiToolClass::Edit},
        {"sak_provider_gateway", "provider_status", AiToolClass::Read},
        {"sak_provider_gateway", "win32_mcp_call", AiToolClass::Edit},
        {"sak_provider_gateway", "mcp_call", AiToolClass::Shell},
        {"sak_app_action", "list", AiToolClass::Read},
        {"sak_app_action", "run", AiToolClass::Edit},
    };
    for (const auto& expected : cases) {
        const std::optional<AiToolClass> tool_class = AiPermissionEngine::toolClassFor(
            QString::fromLatin1(expected.tool), QString::fromLatin1(expected.operation));
        QVERIFY2(tool_class.has_value() && *tool_class == expected.expected, expected.tool);
    }
}

void AiPermissionEngineTests::unknownToolHasNoClass() {
    QVERIFY(!AiPermissionEngine::toolClassFor(QStringLiteral("format_disk"), QString()));
    QVERIFY(!AiPermissionEngine::toolClassFor(QString(), QString()));
}

namespace {

const QString kPinnedCommand = QStringLiteral("& $dism /Online /Cleanup-Image /ScanHealth");
/// Stands in for the shipped manifest pin (aiShippedBuiltInFlowManifestPin()).
const QString kShippedPin = QString::fromLatin1(
    QCryptographicHash::hash("shipped manifest", QCryptographicHash::Sha256).toHex());

QString sha256Hex(const QString& text) {
    return QString::fromLatin1(
        QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex());
}

/// A pinned built-in workflow step's indirect command, its provenance as the Workflows engine
/// sets it for a byte-for-byte match with the shipped manifest.
AiPermissionQuery pinnedQuery(const QString& command_text) {
    AiPermissionQuery query = queryFor(AiToolClass::Shell, Flag::Obfuscated);
    query.command_text = command_text;
    query.provenance.built_in_pinned = true;
    query.provenance.manifest_sha256 = kShippedPin;
    query.provenance.command_sha256 = sha256Hex(kPinnedCommand);
    return query;
}

AiPermissionSessionState pinnedState() {
    AiPermissionSessionState state = stateFor(kUnattended, Flag::None);
    state.built_in_flow_manifest_pin = kShippedPin;
    return state;
}

}  // namespace

void AiPermissionEngineTests::pinnedBuiltInIndirectionPassesTheInspectionStep() {
    const AiPermissionQuery query = pinnedQuery(kPinnedCommand);
    QVERIFY(AiPermissionEngine::provenanceHonored(query, pinnedState()));
    const AiPermissionJudgement judgement =
        AiPermissionEngine::judge(query, AiAccessMode::UnattendedFullAccess, pinnedState());
    QCOMPARE(judgement.verdict, Verdict::Allow);
}

void AiPermissionEngineTests::indirectionWithoutProvenanceIsFlagged() {
    AiPermissionQuery query = pinnedQuery(kPinnedCommand);
    query.provenance = AiCommandProvenance{};
    const AiPermissionJudgement judgement =
        AiPermissionEngine::judge(query, AiAccessMode::UnattendedFullAccess, pinnedState());
    QCOMPARE(judgement.verdict, Verdict::Deny);
    QCOMPARE(judgement.settled_by, SettledBy::UnattendedObfuscated);
}

void AiPermissionEngineTests::provenanceForAChangedCommandIsFlagged() {
    QString changed = kPinnedCommand;
    changed[changed.size() - 1] = QLatin1Char('X');
    const AiPermissionQuery query = pinnedQuery(changed);
    QVERIFY(!AiPermissionEngine::provenanceHonored(query, pinnedState()));
    const AiPermissionJudgement judgement =
        AiPermissionEngine::judge(query, AiAccessMode::UnattendedFullAccess, pinnedState());
    QCOMPARE(judgement.settled_by, SettledBy::UnattendedObfuscated);
}

void AiPermissionEngineTests::provenanceForAnotherManifestIsFlagged() {
    AiPermissionQuery query = pinnedQuery(kPinnedCommand);
    query.provenance.manifest_sha256 = sha256Hex(QStringLiteral("another manifest"));
    QCOMPARE(AiPermissionEngine::judge(query, AiAccessMode::UnattendedFullAccess, pinnedState())
                 .settled_by,
             SettledBy::UnattendedObfuscated);
    // A build that ships no manifest honors no provenance, whatever the query claims.
    AiPermissionSessionState unpinned = pinnedState();
    unpinned.built_in_flow_manifest_pin.clear();
    query.provenance.manifest_sha256.clear();
    QCOMPARE(
        AiPermissionEngine::judge(query, AiAccessMode::UnattendedFullAccess, unpinned).settled_by,
        SettledBy::UnattendedObfuscated);
}

void AiPermissionEngineTests::pinnedCatastrophicStepIsStillRefused() {
    AiPermissionQuery query = queryFor(AiToolClass::Shell, Flag::Catastrophic);
    query.obfuscated = true;
    query.command_text = kPinnedCommand;
    query.provenance = pinnedQuery(kPinnedCommand).provenance;
    QVERIFY(AiPermissionEngine::provenanceHonored(query, pinnedState()));
    const AiPermissionJudgement judgement =
        AiPermissionEngine::judge(query, AiAccessMode::UnattendedFullAccess, pinnedState());
    QCOMPARE(judgement.verdict, Verdict::Deny);
    QCOMPARE(judgement.settled_by, SettledBy::UnattendedCatastrophic);
    QVERIFY(judgement.catastrophic);
}

// The whole path a built-in workflow's `& $dism` takes: the policy escalates the indirection to a
// catastrophic gate, which Unattended refuses; with honored provenance it runs, and the same
// text changed by one byte is refused again.
void AiPermissionEngineTests::pinnedBuiltInStepPassesWithTheRealPolicyDecision() {
    AiToolCallRequest request;
    request.tool_name = kTool;
    request.command_preview = kPinnedCommand;
    AiPermissionQuery query = pinnedQuery(kPinnedCommand);
    query.policy_decision = evaluateToolPolicy(AiToolPolicy::MutatingRequiresLease, request);
    QVERIFY(query.policy_decision.catastrophic_change);
    QVERIFY(query.policy_decision.catastrophic_from_indirection_only);
    QCOMPARE(
        AiPermissionEngine::judge(query, AiAccessMode::UnattendedFullAccess, pinnedState()).verdict,
        Verdict::Allow);
    AiPermissionQuery unpinned = query;
    unpinned.provenance = AiCommandProvenance{};
    QCOMPARE(AiPermissionEngine::judge(unpinned, AiAccessMode::UnattendedFullAccess, pinnedState())
                 .settled_by,
             SettledBy::UnattendedCatastrophic);
    AiPermissionQuery changed = query;
    changed.command_text = kPinnedCommand + QLatin1Char(' ');
    QCOMPARE(AiPermissionEngine::judge(changed, AiAccessMode::UnattendedFullAccess, pinnedState())
                 .settled_by,
             SettledBy::UnattendedCatastrophic);
    // Catastrophic text behind the same indirection keeps its gate, provenance or not.
    request.command_preview = QStringLiteral("& $fmt; Format-Volume -DriveLetter D");
    AiPermissionQuery wipe = pinnedQuery(request.command_preview);
    wipe.provenance.command_sha256 = sha256Hex(request.command_preview);
    wipe.policy_decision = evaluateToolPolicy(AiToolPolicy::MutatingRequiresLease, request);
    QVERIFY(!wipe.policy_decision.catastrophic_from_indirection_only);
    QCOMPARE(AiPermissionEngine::judge(wipe, AiAccessMode::UnattendedFullAccess, pinnedState())
                 .settled_by,
             SettledBy::UnattendedCatastrophic);
}

QTEST_GUILESS_MAIN(AiPermissionEngineTests)
#include "test_ai_permission_engine.moc"
