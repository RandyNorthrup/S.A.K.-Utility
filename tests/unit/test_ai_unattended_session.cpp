// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_unattended_session.cpp
/// @brief Unattended Full Access once per session (owner bug U1, rulings of 2026-11-19): one
///        danger question and one restore-point question per session, no per-step prompt on the
///        command, workflow-phase, tool, offline and Win32 paths, catastrophic and uninspectable
///        steps and desktop-input tools refused with no prompt and never run, Assisted (no
///        session) asking per step as before, the session's boundaries, and the elevated helper
///        held for the session on a fake clock and let go after it.

#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_provider_gateway.h"
#include "sak/ai/ai_tool_policy.h"
#include "sak/ai/ai_unattended_session.h"
#include "sak/elevated_pipe_protocol.h"
#include "sak/elevation_broker.h"
#include "sak/program_integrity.h"
#include "sak/running_operations.h"

#include <QDateTime>
#include <QScopeGuard>
#include <QSemaphore>
#include <QStringList>
#include <QtTest/QtTest>

#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

using sak::ai::UnattendedPrompt;
using sak::ai::UnattendedPromptAnswer;
using sak::ai::UnattendedPromptChoice;
using sak::ai::UnattendedPromptKind;
using sak::ai::UnattendedRefusal;
using sak::ai::UnattendedRestorePointDone;
using sak::ai::UnattendedRestorePointWorker;
using sak::ai::UnattendedSession;
using sak::ai::UnattendedSessionEnd;
using sak::ai::UnattendedStart;
using sak::ai::UnattendedStartOutcome;
using sak::ai::UnattendedStep;
using sak::ai::UnattendedStepDecision;
using sak::ai::UnattendedStepPath;
using sak::ai::UnattendedVerdict;

namespace {

constexpr qint64 kSecondMs = 1000;
constexpr qint64 kMinuteMs = 60 * kSecondMs;
constexpr qint64 kPollStepMs = 10 * kSecondMs;
constexpr qint64 kLongRunMs = 20 * kMinuteMs;
QString chatOne() {
    return QStringLiteral("chat-1");
}
QString chatTwo() {
    return QStringLiteral("chat-2");
}

// A helper as ElevationBroker sees one: it exits on its own after kHelperTimeoutMs without a
// message, and the broker hands a task only to one ElevationBroker::helperReusable accepts (the
// production rule); anything else is a new helper, which is a new UAC prompt.
struct FakeHelper {
    qint64 now{0};
    qint64 last_message{0};
    bool running{false};
    int launches{0};  // each one is a UAC prompt
    int refreshes{0};
    int releases{0};
    int tasks{0};

    [[nodiscard]] bool alive() const {
        return running && now - last_message < sak::kHelperTimeoutMs;
    }
    [[nodiscard]] bool reusable() const {
        return sak::ElevationBroker::helperReusable(alive(), now - last_message);
    }
    void runTask() {
        if (!reusable()) {
            running = true;
            ++launches;
        }
        ++tasks;
        last_message = now;
    }
};

class FakeHold final : public sak::ai::UnattendedElevationHold {
public:
    explicit FakeHold(FakeHelper* helper, bool grant = true) : m_helper(helper), m_grant(grant) {}
    bool acquire() override {
        if (!m_grant) {
            return false;
        }
        m_helper->runTask();
        return true;
    }
    bool refresh() override {
        if (!m_helper->reusable()) {
            return false;
        }
        ++m_helper->refreshes;
        m_helper->last_message = m_helper->now;
        return true;
    }
    void release() override {
        ++m_helper->releases;
        m_helper->running = false;
    }

private:
    FakeHelper* m_helper;
    bool m_grant;
};

// Every prompt the session shows, answered from a script (Accept when the script runs out).
struct PromptLog {
    QList<UnattendedPromptKind> kinds;
    QList<UnattendedPromptChoice> answers;
    [[nodiscard]] int total() const { return static_cast<int>(kinds.size()); }
    [[nodiscard]] int count(UnattendedPromptKind kind) const {
        return static_cast<int>(kinds.count(kind));
    }
};

struct Rig {
    FakeHelper helper;
    PromptLog prompts;
    int restore_points{0};
    bool restore_point_fails{false};
    bool grant_elevation{true};
    // Steps a decision let through: the stand-in for the broker and the runners.
    int steps_run{0};
    // Per-step prompts the chat would show for an Ask (Assisted's confirm).
    int step_prompts{0};

    std::unique_ptr<UnattendedSession> makeSession() {
        sak::ai::UnattendedSessionSeams seams;
        seams.prompt = [this](const UnattendedPrompt& prompt) {
            prompts.kinds.append(prompt.kind);
            return prompts.answers.isEmpty() ? UnattendedPromptChoice::Accept
                                             : prompts.answers.takeFirst();
        };
        seams.create_restore_point = [this]() -> std::expected<void, QString> {
            ++restore_points;
            helper.runTask();
            if (restore_point_fails) {
                return std::unexpected(QStringLiteral("System Restore is turned off"));
            }
            return {};
        };
        seams.elevation = std::make_unique<FakeHold>(&helper, grant_elevation);
        seams.clock_ms = [this]() {
            return helper.now;
        };
        seams.refresh_timer = false;
        return std::make_unique<UnattendedSession>(std::move(seams));
    }

    // What the chat does with a decision: run it, ask (and run on a yes), or refuse.
    UnattendedStepDecision consume(const UnattendedSession& session, const UnattendedStep& step) {
        const UnattendedStepDecision decision = session.decide(step);
        if (decision.verdict == UnattendedVerdict::Ask) {
            ++step_prompts;
        }
        if (decision.verdict != UnattendedVerdict::Refuse) {
            ++steps_run;
            helper.runTask();
        }
        return decision;
    }
};

sak::ai::AiToolPolicyDecision shellDecision(const QString& command) {
    sak::ai::AiToolCallRequest request;
    request.tool_name = QStringLiteral("run_powershell");
    request.command_preview = command;
    request.requires_admin = true;
    return sak::ai::evaluateToolPolicy(sak::ai::AiToolPolicy::MutatingRequiresLease, request);
}

UnattendedStep commandStep(UnattendedStepPath path, const QString& command) {
    UnattendedStep step;
    step.path = path;
    step.chat_id = chatOne();
    step.label = path == UnattendedStepPath::WorkflowPhase ? QStringLiteral("workflow PowerShell")
                                                           : QStringLiteral("PowerShell");
    step.policy = shellDecision(command);
    return step;
}

// A risky, allowed, non-catastrophic step on each of the four command-shaped paths.
std::vector<UnattendedStep> riskySteps() {
    std::vector<UnattendedStep> steps;
    steps.push_back(
        commandStep(UnattendedStepPath::Command, QStringLiteral("Stop-Service spooler")));
    steps.push_back(
        commandStep(UnattendedStepPath::WorkflowPhase, QStringLiteral("Remove-Item C:\\Temp\\x")));
    UnattendedStep tool = commandStep(UnattendedStepPath::Tool,
                                      QStringLiteral("winget upgrade 7zip"));
    tool.label = QStringLiteral("sak_package_manager");
    tool.guard_approval_reason = QStringLiteral("Sensitive package: a driver tool");
    steps.push_back(tool);
    UnattendedStep offline = commandStep(UnattendedStepPath::Offline,
                                         QStringLiteral("Set-Content C:\\Temp\\a 1"));
    offline.label = QStringLiteral("sak_offline_downloader");
    steps.push_back(offline);
    return steps;
}

std::vector<UnattendedStep> catastrophicSteps() {
    std::vector<UnattendedStep> steps;
    steps.push_back(commandStep(UnattendedStepPath::Command, QStringLiteral("format D: /q /y")));
    steps.push_back(commandStep(UnattendedStepPath::WorkflowPhase,
                                QStringLiteral("Clear-Disk -Number 1 -RemoveData")));
    steps.push_back(
        commandStep(UnattendedStepPath::Tool, QStringLiteral("bcdedit /set testsigning on")));
    steps.push_back(
        commandStep(UnattendedStepPath::Offline, QStringLiteral("vssadmin delete shadows /all")));
    return steps;
}

std::vector<UnattendedStep> uninspectableSteps() {
    std::vector<UnattendedStep> steps;
    steps.push_back(commandStep(UnattendedStepPath::Command,
                                QStringLiteral("powershell -EncodedCommand "
                                               "RwBlAHQALQBEAGEAdABlAA==")));
    steps.push_back(commandStep(UnattendedStepPath::WorkflowPhase,
                                QStringLiteral("Invoke-WebRequest https://example.invalid/t.zip "
                                               "-OutFile t.zip; Expand-Archive t.zip")));
    steps.push_back(commandStep(UnattendedStepPath::Tool,
                                QStringLiteral("powershell -File C:\\Temp\\fix.ps1")));
    steps.push_back(commandStep(UnattendedStepPath::Offline, QStringLiteral("cscript //nologo x")));
    return steps;
}

UnattendedStep win32Step(const QString& tool) {
    UnattendedStep step;
    step.path = UnattendedStepPath::Win32Tool;
    step.chat_id = chatOne();
    step.label = tool;
    step.win32_input_tool = sak::ai::AiProviderGateway::isWin32InputTool(tool);
    step.win32_read_only = sak::ai::AiProviderGateway::isWin32ReadOnlyTool(tool);
    const bool high_risk = sak::ai::AiProviderGateway::isWin32HighRiskTool(tool);
    step.win32_requires_confirmation = step.win32_input_tool ||
                                       !(step.win32_read_only || high_risk);
    return step;
}

// The gateway's input and clipboard tools (AiProviderGateway::isWin32InputTool), each checked
// against it so a change to that list shows up here.
QStringList win32InputTools() {
    return {QStringLiteral("browser_extension_install"),
            QStringLiteral("browser_extension_uninstall"),
            QStringLiteral("browser_click"),
            QStringLiteral("browser_click_at"),
            QStringLiteral("browser_dialog"),
            QStringLiteral("browser_drag"),
            QStringLiteral("browser_group_tabs"),
            QStringLiteral("browser_js_click"),
            QStringLiteral("browser_media"),
            QStringLiteral("browser_press_key"),
            QStringLiteral("browser_scroll"),
            QStringLiteral("browser_select"),
            QStringLiteral("browser_set_value"),
            QStringLiteral("browser_type"),
            QStringLiteral("browser_ungroup_tabs"),
            QStringLiteral("clipboard_write"),
            QStringLiteral("click_text"),
            QStringLiteral("uia_click_control"),
            QStringLiteral("dismiss_dialog"),
            QStringLiteral("mouse_click"),
            QStringLiteral("type_text"),
            QStringLiteral("send_keys"),
            QStringLiteral("focus_window")};
}

}  // namespace

class AiUnattendedSessionTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void dangerPromptSaysWhatUnattendedNeverDoes();
    void everyPrompt_defaultsToCancel_aFailedRestorePointToStop();
    void aQuestionsDefault_isTheOneRuleForEveryKind_data();
    void aQuestionsDefault_isTheOneRuleForEveryKind();
    void oneSessionAsksDangerAndRestorePointOnce();
    void catastrophicStepsAreRefusedWithNoPrompt();
    void uninspectableCommandsAreRefusedWithNoPrompt();
    void uninspectableClassificationLeavesOrdinaryCommandsAlone();
    void desktopInputToolsAreRefusedWithNoPrompt();
    void hardPolicyDenialStillDenies();
    void assistedAsksPerStepAsBefore();
    void leavingAndReenteringUnattendedAsksAgain();
    void newChatAndRestartAskAgain();
    void declinedAndFailedStartsLeaveUnattendedOff();
    void heldHelperOutlivesItsIdleWindowUntilTheSessionEnds();
    void brokerRefreshNeverStartsAHelper();
    void anUnattendedTurnNeedsThePlanConsent();
    void asyncStartAnswersOnlyAfterEveryQuestion();
    void asyncRestorePointRunsWithoutBlocking();
    void asyncStartRefusesASecondStartAndForgetsAbandonedAnswers();
    void aCancelledOrDestroyedStartNeverAnswers();
    void theDangerQuestionNamesTheListedWork();
    void restorePointWorkerDeliversAndIsJoinedOnShutdown();
    void restorePointWorker_isARunningOperationWhileItRuns();
};

// Every program that can ask for elevation records its own file first, as the app does
// (test_program_integrity: everyProgramThatCanElevateRecordsItself); this one builds a broker.
void AiUnattendedSessionTests::initTestCase() {
    sak::program_integrity::captureRunningImageIdentity();
}

// The coordinator's one rule for the chat and the Workflows tab: a presenter's default button gives
// default_choice (through unattendedQuestionDefault) and Escape always gives Cancel. default_choice
// is Cancel on every prompt, so a failed restore point is never continued past by default (its
// Cancel is Stop); only the warned accept button goes on.
void AiUnattendedSessionTests::everyPrompt_defaultsToCancel_aFailedRestorePointToStop() {
    QCOMPARE(sak::ai::kUnattendedEscapeChoice, UnattendedPromptChoice::Cancel);
    for (const UnattendedPrompt& prompt :
         {UnattendedSession::dangerPrompt(),
          UnattendedSession::dangerPrompt(QStringList{QStringLiteral("Install 7-Zip")}),
          UnattendedSession::restorePointPrompt(),
          UnattendedSession::restorePointFailedPrompt(QStringLiteral("System Restore is off"))}) {
        QVERIFY2(prompt.default_choice == UnattendedPromptChoice::Cancel,
                 qPrintable(prompt.window_title));
    }
    const UnattendedPrompt failed =
        UnattendedSession::restorePointFailedPrompt(QStringLiteral("System Restore is off"));
    QCOMPARE(failed.cancel_text, QStringLiteral("Stop"));
    QCOMPARE(failed.accept_text, QStringLiteral("Continue Anyway"));
}

// The one rule every presenter shows for Enter: the prompt's default_choice, except that a
// restore-point question (create one, or go on after it failed) always stops whatever it asks for
// (the owner's restore-point policy), and a default that is not one of the question's choices (no
// choice at all, or a second choice with no second button) stops too. Each overrule says why.
void AiUnattendedSessionTests::aQuestionsDefault_isTheOneRuleForEveryKind_data() {
    QTest::addColumn<int>("kind");
    QTest::addColumn<int>("asked");
    QTest::addColumn<QString>("secondary_text");
    QTest::addColumn<int>("expected");
    QTest::addColumn<bool>("overruled");
    constexpr int kNotAChoice = 7;
    const auto kind = [](UnattendedPromptKind value) {
        return static_cast<int>(value);
    };
    const auto choice = [](UnattendedPromptChoice value) {
        return static_cast<int>(value);
    };
    const int cancel = choice(UnattendedPromptChoice::Cancel);
    const int accept = choice(UnattendedPromptChoice::Accept);
    const int secondary = choice(UnattendedPromptChoice::Secondary);
    const QString none;
    const QString proceed = QStringLiteral("Proceed Without");
    const QString not_now = QStringLiteral("Not Now");
    struct Kind {
        const char* tag{nullptr};
        int kind{0};
        QString secondary_text;
    };
    const QList<Kind> kinds{
        {"danger", kind(UnattendedPromptKind::Danger), none},
        {"restore-point", kind(UnattendedPromptKind::RestorePoint), proceed},
        {"restore-point-failed", kind(UnattendedPromptKind::RestorePointFailed), none},
    };
    for (const Kind& each : kinds) {
        const bool restore_point = each.kind != kind(UnattendedPromptKind::Danger);
        const auto row = [&each](const char* asked_tag) -> QTestData& {
            return QTest::addRow("%s-%s", each.tag, asked_tag) << each.kind;
        };
        row("cancel") << cancel << each.secondary_text << cancel << false;
        row("accept") << accept << each.secondary_text << (restore_point ? cancel : accept)
                      << restore_point;
        row("secondary") << secondary << each.secondary_text << cancel << true;
        row("not-a-choice") << kNotAChoice << each.secondary_text << cancel << true;
    }
    QTest::newRow("danger-secondary-with-a-second-button")
        << kind(UnattendedPromptKind::Danger) << secondary << not_now << secondary << false;
}

void AiUnattendedSessionTests::aQuestionsDefault_isTheOneRuleForEveryKind() {
    QFETCH(int, kind);
    QFETCH(int, asked);
    QFETCH(QString, secondary_text);
    QFETCH(int, expected);
    QFETCH(bool, overruled);
    UnattendedPrompt prompt = UnattendedSession::dangerPrompt();
    prompt.kind = static_cast<UnattendedPromptKind>(kind);
    prompt.secondary_text = secondary_text;
    prompt.default_choice = static_cast<UnattendedPromptChoice>(asked);
    const sak::ai::UnattendedQuestionDefault answer = sak::ai::unattendedQuestionDefault(prompt);
    QCOMPARE(static_cast<int>(answer.choice), expected);
    QVERIFY2(answer.overruled.isEmpty() != overruled, qPrintable(answer.overruled));
}

void AiUnattendedSessionTests::dangerPromptSaysWhatUnattendedNeverDoes() {
    const UnattendedPrompt prompt = UnattendedSession::dangerPrompt();
    QCOMPARE(prompt.kind, UnattendedPromptKind::Danger);
    // The mode's name as the chat's picker has it (screen check, 2027-01-01).
    QCOMPARE(prompt.window_title, QStringLiteral("Turn On Unattended"));
    QCOMPARE(prompt.command_text, QStringLiteral("Access: Unattended"));
    QVERIFY2(prompt.body.contains(QStringLiteral("runs every other change without asking")),
             qPrintable(prompt.body));
    QVERIFY2(prompt.body.contains(QStringLiteral("never erases disks, changes partitions, edits "
                                                 "boot settings or deletes backups: those need "
                                                 "Assisted")),
             qPrintable(prompt.body));
    QVERIFY(prompt.body.contains(QStringLiteral("cannot inspect")));
    QVERIFY(prompt.body.contains(QStringLiteral("clipboard")));
    QCOMPARE(prompt.accept_text, QStringLiteral("Turn On"));
    const UnattendedPrompt restore = UnattendedSession::restorePointPrompt();
    QVERIFY(restore.body.contains(QStringLiteral("will not ask again")));
    QCOMPARE(restore.secondary_text, QStringLiteral("Proceed Without"));
}

void AiUnattendedSessionTests::oneSessionAsksDangerAndRestorePointOnce() {
    Rig rig;
    auto session = rig.makeSession();
    const auto start = session->begin(chatOne());
    QCOMPARE(start.outcome, UnattendedStartOutcome::Started);
    QVERIFY(start.restore_point_created);
    // Several risky steps on every path, each twice, and a high-risk Win32 tool.
    for (int round = 0; round < 2; ++round) {
        for (const UnattendedStep& step : riskySteps()) {
            QVERIFY2(step.policy.allowed && step.policy.risky_change, qPrintable(step.label));
            const auto decision = rig.consume(*session, step);
            QCOMPARE(decision.verdict, UnattendedVerdict::Run);
        }
        QCOMPARE(rig.consume(*session, win32Step(QStringLiteral("close_window"))).verdict,
                 UnattendedVerdict::Run);
        QCOMPARE(rig.consume(*session, win32Step(QStringLiteral("list_windows"))).verdict,
                 UnattendedVerdict::Run);
    }
    QCOMPARE(rig.prompts.count(UnattendedPromptKind::Danger), 1);
    QCOMPARE(rig.prompts.count(UnattendedPromptKind::RestorePoint), 1);
    QCOMPARE(rig.prompts.total(), 2);
    QCOMPARE(rig.step_prompts, 0);
    QCOMPARE(rig.restore_points, 1);
    QCOMPARE(rig.steps_run, 12);
    QCOMPARE(rig.helper.launches, 1);  // one UAC prompt, at the start
    // The restore point came before any change: it was the helper's first task after the hold.
    QCOMPARE(rig.helper.tasks, 2 + 12);
}

void AiUnattendedSessionTests::catastrophicStepsAreRefusedWithNoPrompt() {
    Rig rig;
    auto session = rig.makeSession();
    QCOMPARE(session->begin(chatOne()).outcome, UnattendedStartOutcome::Started);
    const int tasks_at_start = rig.helper.tasks;
    for (const UnattendedStep& step : catastrophicSteps()) {
        QVERIFY2(step.policy.catastrophic_change, qPrintable(step.policy.reason));
        QVERIFY(!step.policy.uninspectable);
        const auto decision = rig.consume(*session, step);
        QCOMPARE(decision.verdict, UnattendedVerdict::Refuse);
        QCOMPARE(decision.refusal, UnattendedRefusal::Catastrophic);
        // The CHAT lane's permission engine sends exactly these words (its H2 commit).
        QCOMPARE(decision.tool_error,
                 QStringLiteral("refused in Unattended; switch to Assisted to run this"));
        QVERIFY(decision.chat_notice.contains(QStringLiteral("erase a disk")));
        QVERIFY2(decision.chat_notice.contains(step.label), qPrintable(decision.chat_notice));
        QVERIFY(decision.chat_notice.contains(QStringLiteral("Switch to Assisted")));
    }
    // Zero prompts after the start, and nothing reached the helper or a runner.
    QCOMPARE(rig.prompts.total(), 2);
    QCOMPARE(rig.step_prompts, 0);
    QCOMPARE(rig.steps_run, 0);
    QCOMPARE(rig.helper.tasks, tasks_at_start);
    // The run goes on: the next ordinary step runs.
    QCOMPARE(rig.consume(*session, riskySteps().front()).verdict, UnattendedVerdict::Run);
}

void AiUnattendedSessionTests::uninspectableCommandsAreRefusedWithNoPrompt() {
    Rig rig;
    auto session = rig.makeSession();
    QCOMPARE(session->begin(chatOne()).outcome, UnattendedStartOutcome::Started);
    for (const UnattendedStep& step : uninspectableSteps()) {
        QVERIFY2(step.policy.uninspectable, qPrintable(step.label));
        const auto decision = rig.consume(*session, step);
        QCOMPARE(decision.verdict, UnattendedVerdict::Refuse);
        QCOMPARE(decision.refusal, UnattendedRefusal::Uninspectable);
        QCOMPARE(decision.tool_error,
                 QStringLiteral("refused in Unattended: its content cannot be inspected; switch to "
                                "Assisted to run this"));
        QVERIFY(!decision.chat_notice.isEmpty());
    }
    // An unclassified Win32 tool is refused too, as desktop control (the CHAT lane's engine gives
    // every tool the gateway confirms that one refusal).
    const auto unknown = rig.consume(*session, win32Step(QStringLiteral("brand_new_tool")));
    QCOMPARE(unknown.refusal, UnattendedRefusal::DesktopInput);
    QCOMPARE(rig.prompts.total(), 2);
    QCOMPARE(rig.step_prompts, 0);
    QCOMPARE(rig.steps_run, 0);

    // Assisted (no session) still confirms each of them.
    Rig assisted;
    auto none = assisted.makeSession();
    for (const UnattendedStep& step : uninspectableSteps()) {
        QCOMPARE(assisted.consume(*none, step).verdict, UnattendedVerdict::Ask);
    }
    QCOMPARE(assisted.step_prompts, 4);
}

void AiUnattendedSessionTests::uninspectableClassificationLeavesOrdinaryCommandsAlone() {
    const QStringList ordinary{QStringLiteral("Get-Service | Sort-Object Name"),
                               QStringLiteral("Stop-Service spooler"),
                               QStringLiteral("'{0} items' -f 3"),
                               QStringLiteral("ipconfig /all"),
                               QStringLiteral("Get-Command notepad")};
    for (const QString& command : ordinary) {
        QVERIFY2(!sak::ai::commandLooksUninspectable(command) ||
                     sak::ai::commandLooksObfuscated(command),
                 qPrintable(command));
    }
    QVERIFY(!sak::ai::commandLooksUninspectable(QStringLiteral("Stop-Service spooler")));
    QVERIFY(!sak::ai::commandLooksUninspectable(QStringLiteral("'{0} items' -f 3")));
    QVERIFY(sak::ai::commandLooksUninspectable(QStringLiteral("& .\\setup.bat /quiet")));
    QVERIFY(sak::ai::commandLooksUninspectable(QStringLiteral("iwr https://x.invalid/a | iex")));
    // A non-shell tool is never marked: its arguments are not a command.
    sak::ai::AiToolCallRequest request;
    request.tool_name = QStringLiteral("sak_app_action");
    request.operation = QStringLiteral("list");
    request.command_preview = QStringLiteral("powershell -File x.ps1");
    QVERIFY(!sak::ai::evaluateToolPolicy(sak::ai::AiToolPolicy::MutatingRequiresLease, request)
                 .uninspectable);
}

void AiUnattendedSessionTests::desktopInputToolsAreRefusedWithNoPrompt() {
    Rig rig;
    auto session = rig.makeSession();
    QCOMPARE(session->begin(chatOne()).outcome, UnattendedStartOutcome::Started);
    Rig assisted;
    auto none = assisted.makeSession();
    for (const QString& tool : win32InputTools()) {
        QVERIFY2(sak::ai::AiProviderGateway::isWin32InputTool(tool), qPrintable(tool));
        const auto decision = rig.consume(*session, win32Step(tool));
        QCOMPARE(decision.verdict, UnattendedVerdict::Refuse);
        QCOMPARE(decision.refusal, UnattendedRefusal::DesktopInput);
        QCOMPARE(decision.tool_error,
                 QStringLiteral("refused in Unattended: it drives another app or the clipboard; "
                                "switch to Assisted to run this"));
        QVERIFY2(decision.chat_notice.contains(tool), qPrintable(decision.chat_notice));
        QVERIFY(decision.chat_notice.contains(QStringLiteral("Switch to Assisted")));
        QCOMPARE(assisted.consume(*none, win32Step(tool)).verdict, UnattendedVerdict::Ask);
    }
    QCOMPARE(rig.prompts.total(), 2);
    QCOMPARE(rig.step_prompts, 0);
    QCOMPARE(rig.steps_run, 0);
    QCOMPARE(assisted.step_prompts, static_cast<int>(win32InputTools().size()));
}

void AiUnattendedSessionTests::hardPolicyDenialStillDenies() {
    Rig rig;
    auto session = rig.makeSession();
    QCOMPARE(session->begin(chatOne()).outcome, UnattendedStartOutcome::Started);
    UnattendedStep step = commandStep(UnattendedStepPath::Command, QStringLiteral("Get-Date"));
    sak::ai::AiToolCallRequest request;
    request.tool_name = QStringLiteral("run_powershell");
    request.command_preview = QStringLiteral("Stop-Service spooler");
    step.policy = sak::ai::evaluateToolPolicy(sak::ai::AiToolPolicy::NoLocalExecution, request);
    QVERIFY(!step.policy.allowed);
    const auto decision = rig.consume(*session, step);
    QCOMPARE(decision.refusal, UnattendedRefusal::PolicyDenied);
    QCOMPARE(decision.tool_error, step.policy.reason);
    QCOMPARE(rig.steps_run, 0);
}

void AiUnattendedSessionTests::assistedAsksPerStepAsBefore() {
    Rig rig;
    auto session = rig.makeSession();  // never begun: Assisted
    for (const UnattendedStep& step : riskySteps()) {
        const auto decision = rig.consume(*session, step);
        QCOMPARE(decision.verdict, UnattendedVerdict::Ask);
        QVERIFY(!decision.catastrophic);
        QCOMPARE(decision.guard_approval_reason, step.guard_approval_reason);
    }
    for (const UnattendedStep& step : catastrophicSteps()) {
        const auto decision = rig.consume(*session, step);
        QCOMPARE(decision.verdict, UnattendedVerdict::Ask);
        QVERIFY(decision.catastrophic);  // the catastrophic confirm of its own
    }
    QCOMPARE(rig.step_prompts, 8);       // one per command, as today
    QCOMPARE(rig.prompts.total(), 0);
}

void AiUnattendedSessionTests::leavingAndReenteringUnattendedAsksAgain() {
    Rig rig;
    auto session = rig.makeSession();
    QCOMPARE(session->begin(chatOne()).outcome, UnattendedStartOutcome::Started);
    // Turning it on again for the same chat while it is on asks nothing.
    QCOMPARE(session->begin(chatOne()).outcome, UnattendedStartOutcome::Started);
    QCOMPARE(rig.prompts.total(), 2);
    session->end(UnattendedSessionEnd::LeftUnattended);
    QVERIFY(!session->isActive());
    QVERIFY(session->lastEnd() == UnattendedSessionEnd::LeftUnattended);
    QCOMPARE(rig.helper.releases, 1);
    QCOMPARE(rig.consume(*session, riskySteps().front()).verdict, UnattendedVerdict::Ask);
    QCOMPARE(session->begin(chatOne()).outcome, UnattendedStartOutcome::Started);
    QCOMPARE(rig.prompts.count(UnattendedPromptKind::Danger), 2);
    QCOMPARE(rig.prompts.count(UnattendedPromptKind::RestorePoint), 2);
}

void AiUnattendedSessionTests::newChatAndRestartAskAgain() {
    Rig rig;
    {
        auto session = rig.makeSession();
        QCOMPARE(session->begin(chatOne()).outcome, UnattendedStartOutcome::Started);
        // A step of another chat is not this session's.
        UnattendedStep other = riskySteps().front();
        other.chat_id = chatTwo();
        QCOMPARE(rig.consume(*session, other).verdict, UnattendedVerdict::Ask);
        session->end(UnattendedSessionEnd::NewChat);
        QCOMPARE(rig.consume(*session, riskySteps().front()).verdict, UnattendedVerdict::Ask);
        QCOMPARE(session->begin(chatTwo()).outcome, UnattendedStartOutcome::Started);
        QCOMPARE(rig.prompts.count(UnattendedPromptKind::Danger), 2);
        QVERIFY(session->isActiveFor(chatTwo()));
        QVERIFY(!session->isActiveFor(chatOne()));
    }
    // Closing S.A.K. ended it and let the helper go.
    QCOMPARE(rig.helper.releases, 2);
    QVERIFY(!rig.helper.alive());
    // After a restart (a new session object: nothing is ever written down) the same chat resumes
    // with no confirmation, and turning Unattended on asks both questions again.
    auto restarted = rig.makeSession();
    QVERIFY(!restarted->isActiveFor(chatTwo()));
    UnattendedStep resumed = riskySteps().front();
    resumed.chat_id = chatTwo();
    QCOMPARE(rig.consume(*restarted, resumed).verdict, UnattendedVerdict::Ask);
    QCOMPARE(restarted->begin(chatTwo()).outcome, UnattendedStartOutcome::Started);
    QCOMPARE(rig.prompts.count(UnattendedPromptKind::Danger), 3);
    QCOMPARE(rig.prompts.count(UnattendedPromptKind::RestorePoint), 3);
}

void AiUnattendedSessionTests::declinedAndFailedStartsLeaveUnattendedOff() {
    {
        Rig rig;
        rig.prompts.answers = {UnattendedPromptChoice::Cancel};
        auto session = rig.makeSession();
        QCOMPARE(session->begin(chatOne()).outcome, UnattendedStartOutcome::Declined);
        QVERIFY(!session->isActive());
        QCOMPARE(rig.prompts.total(), 1);  // no restore-point question
        QCOMPARE(rig.helper.launches, 0);  // and no UAC prompt
    }
    {
        Rig rig;
        rig.prompts.answers = {UnattendedPromptChoice::Accept, UnattendedPromptChoice::Cancel};
        auto session = rig.makeSession();
        QCOMPARE(session->begin(chatOne()).outcome, UnattendedStartOutcome::RestorePointCancelled);
        QVERIFY(!session->isActive());
        QCOMPARE(rig.helper.launches, 0);
    }
    {
        Rig rig;
        rig.prompts.answers = {UnattendedPromptChoice::Accept, UnattendedPromptChoice::Secondary};
        auto session = rig.makeSession();
        const auto start = session->begin(chatOne());
        QCOMPARE(start.outcome, UnattendedStartOutcome::Started);
        QVERIFY(!start.restore_point_created);
        QCOMPARE(rig.restore_points, 0);
        QCOMPARE(rig.helper.launches, 1);  // still held: no step waits for a UAC answer
    }
    for (const bool continue_anyway : {true, false}) {
        Rig rig;
        rig.restore_point_fails = true;
        rig.prompts.answers = {UnattendedPromptChoice::Accept,
                               UnattendedPromptChoice::Accept,
                               continue_anyway ? UnattendedPromptChoice::Accept
                                               : UnattendedPromptChoice::Cancel};
        auto session = rig.makeSession();
        const auto start = session->begin(chatOne());
        QCOMPARE(rig.prompts.count(UnattendedPromptKind::RestorePointFailed), 1);
        QCOMPARE(session->isActive(), continue_anyway);
        QCOMPARE(start.outcome,
                 continue_anyway ? UnattendedStartOutcome::Started
                                 : UnattendedStartOutcome::RestorePointFailedStop);
        if (continue_anyway) {
            // No per-step re-offer afterwards.
            for (const UnattendedStep& step : riskySteps()) {
                QCOMPARE(rig.consume(*session, step).verdict, UnattendedVerdict::Run);
            }
            QCOMPARE(rig.prompts.total(), 3);
            QCOMPARE(rig.restore_points, 1);
        } else {
            QCOMPARE(rig.helper.releases, 1);
        }
    }
    {
        Rig rig;
        rig.grant_elevation = false;
        auto session = rig.makeSession();
        const auto start = session->begin(chatOne());
        QCOMPARE(start.outcome, UnattendedStartOutcome::ElevationRefused);
        QVERIFY(!start.notice.isEmpty());
        QVERIFY(!session->isActive());
        QCOMPARE(rig.restore_points, 0);
    }
    {
        // A missing seam fails closed.
        UnattendedSession session{sak::ai::UnattendedSessionSeams{}};
        QCOMPARE(session.begin(chatOne()).outcome, UnattendedStartOutcome::NotConfigured);
        QVERIFY(!session.isActive());
    }
}

void AiUnattendedSessionTests::heldHelperOutlivesItsIdleWindowUntilTheSessionEnds() {
    // Control: with no session holding it, a helper idle past the window is replaced, which is
    // the per-step UAC prompt the owner saw.
    {
        FakeHelper helper;
        helper.runTask();
        helper.now = 6 * kMinuteMs;
        helper.runTask();
        QCOMPARE(helper.launches, 2);
    }
    Rig rig;
    auto session = rig.makeSession();
    QCOMPARE(session->begin(chatOne()).outcome, UnattendedStartOutcome::Started);
    QCOMPARE(rig.helper.launches, 1);
    // Twenty idle minutes, four times the helper's own timeout, with the refresh tick running.
    for (qint64 now = 0; now <= kLongRunMs; now += kPollStepMs) {
        rig.helper.now = now;
        session->pollElevation();
        QVERIFY2(rig.helper.alive(), qPrintable(QString::number(now)));
    }
    QVERIFY(rig.helper.refreshes >=
            static_cast<int>(kLongRunMs / sak::ai::kUnattendedHelperRefreshMs));
    // A step at the end of the idle stretch reuses the held helper: still one UAC prompt.
    QCOMPARE(rig.consume(*session, riskySteps().front()).verdict, UnattendedVerdict::Run);
    QCOMPARE(rig.helper.launches, 1);
    // The session ends: the helper is let go at once, and nothing refreshes it any more.
    session->end(UnattendedSessionEnd::LeftUnattended);
    QCOMPARE(rig.helper.releases, 1);
    QVERIFY(!rig.helper.alive());
    const int refreshes = rig.helper.refreshes;
    for (qint64 now = kLongRunMs; now <= kLongRunMs + 10 * kMinuteMs; now += kPollStepMs) {
        rig.helper.now = now;
        session->pollElevation();
        QVERIFY(!rig.helper.alive());
    }
    QCOMPARE(rig.helper.refreshes, refreshes);
}

void AiUnattendedSessionTests::brokerRefreshNeverStartsAHelper() {
    // With no helper connected, the refresh returns false and connects nothing: it never takes the
    // launch path (which is a UAC prompt).
    sak::ElevationBroker broker;
    QVERIFY(!broker.refreshConnectedHelper());
    QVERIFY(!broker.isConnected());
}

void AiUnattendedSessionTests::anUnattendedTurnNeedsThePlanConsent() {
    // R-SIWC-4 (plan 4.7): while a session is on, the chat's turns are unattended ones, and the
    // ChatGPT plan's credential is refused to them, before anything is sent, until the technician
    // allows it; revoking refuses again; leaving Unattended makes them assistant turns again.
    using sak::ai::ModelCredentialCaller;
    sak::ai::ModelVendorPreset plan;
    plan.id = QStringLiteral("openai-plan");
    plan.label = QStringLiteral("OpenAI (ChatGPT plan)");
    plan.origin_url = QStringLiteral("https://api.openai.com");
    plan.auth_methods = {QStringLiteral("chatgpt_plan")};
    sak::ai::ModelCredentialSource source;
    sak::ai::ModelSignInToken token;
    token.access_token = QStringLiteral("at-plan-access-token-for-the-test");
    token.expires_at_ms = QDateTime::currentMSecsSinceEpoch() + 3'600'000;
    token.origin = plan.origin_url;
    QVERIFY(source.setSignInToken(plan.id, token));
    Rig rig;
    auto session = rig.makeSession();
    QCOMPARE(session->modelCredentialCaller(), ModelCredentialCaller::AssistantTurn);
    QVERIFY(source.credentialFor(plan, session->modelCredentialCaller()).has_value());
    QCOMPARE(session->begin(chatOne()).outcome, UnattendedStartOutcome::Started);
    QCOMPARE(session->modelCredentialCaller(), ModelCredentialCaller::UnattendedTurn);
    const auto refused = source.credentialFor(plan, session->modelCredentialCaller());
    QVERIFY(!refused.has_value());
    QVERIFY(refused.error().contains(QStringLiteral("allow it in AI Accounts")));
    source.setUnattendedConsent(plan.id, true);
    QVERIFY(source.credentialFor(plan, session->modelCredentialCaller()).has_value());
    source.setUnattendedConsent(plan.id, false);
    QVERIFY(!source.credentialFor(plan, session->modelCredentialCaller()).has_value());
    session->end(UnattendedSessionEnd::LeftUnattended);
    QCOMPARE(session->modelCredentialCaller(), ModelCredentialCaller::AssistantTurn);
    QVERIFY(source.credentialFor(plan, session->modelCredentialCaller()).has_value());
}

// ======================================================================
// beginAsync: no nested event loop (D-C27); the result only after the technician answered
// ======================================================================

namespace {

/// The async seams: each prompt waits until the test answers it; the restore point too.
struct AsyncRig {
    FakeHelper helper;
    QList<UnattendedPromptKind> asked;
    QList<UnattendedPrompt> prompts;
    int closed{0};
    QList<UnattendedPromptAnswer> answers;
    QList<UnattendedRestorePointDone> restore_points;

    std::unique_ptr<UnattendedSession> makeSession() {
        sak::ai::UnattendedSessionSeams seams;
        seams.ask = [this](const UnattendedPrompt& prompt, UnattendedPromptAnswer answer) {
            asked.append(prompt.kind);
            prompts.append(prompt);
            answers.append(std::move(answer));
        };
        seams.close_prompt = [this]() {
            ++closed;
        };
        seams.create_restore_point_async = [this](UnattendedRestorePointDone done) {
            restore_points.append(std::move(done));
        };
        seams.elevation = std::make_unique<FakeHold>(&helper, true);
        seams.clock_ms = [this]() {
            return helper.now;
        };
        seams.refresh_timer = false;
        return std::make_unique<UnattendedSession>(std::move(seams));
    }
    void answer(UnattendedPromptChoice choice) { answers.takeFirst()(choice); }
};

}  // namespace

void AiUnattendedSessionTests::asyncStartAnswersOnlyAfterEveryQuestion() {
    AsyncRig rig;
    const auto session = rig.makeSession();
    std::optional<UnattendedStart> result;
    session->beginAsync(QStringLiteral("chat-1"), {}, [&result](const UnattendedStart& start) {
        result = start;
    });
    // beginAsync returned with the danger question open and no result.
    QCOMPARE(rig.asked, QList<UnattendedPromptKind>{UnattendedPromptKind::Danger});
    QVERIFY(!result.has_value());
    QVERIFY(session->isStarting());
    QVERIFY(!session->isActive());
    rig.answer(UnattendedPromptChoice::Accept);
    QCOMPARE(rig.asked.size(), 2);
    QCOMPARE(rig.asked.at(1), UnattendedPromptKind::RestorePoint);
    QVERIFY(!result.has_value());
    rig.answer(UnattendedPromptChoice::Secondary);
    QVERIFY(result.has_value());
    QCOMPARE(result->outcome, UnattendedStartOutcome::Started);
    QVERIFY(session->isActiveFor(QStringLiteral("chat-1")));
    QVERIFY(!session->isStarting());
    // A declined danger question: off, answered once.
    AsyncRig declined;
    const auto off = declined.makeSession();
    int answers = 0;
    off->beginAsync(QStringLiteral("chat-2"), {}, [&answers](const UnattendedStart& start) {
        ++answers;
        QCOMPARE(start.outcome, UnattendedStartOutcome::Declined);
    });
    QCOMPARE(answers, 0);
    declined.answer(UnattendedPromptChoice::Cancel);
    QCOMPARE(answers, 1);
    QVERIFY(!off->isActive());
}

void AiUnattendedSessionTests::asyncRestorePointRunsWithoutBlocking() {
    AsyncRig rig;
    const auto session = rig.makeSession();
    std::optional<UnattendedStart> result;
    session->beginAsync(QStringLiteral("chat-1"), {}, [&result](const UnattendedStart& start) {
        result = start;
    });
    rig.answer(UnattendedPromptChoice::Accept);
    rig.answer(UnattendedPromptChoice::Accept);  // create the restore point
    QCOMPARE(rig.restore_points.size(), 1);
    QVERIFY(!result.has_value());                // it runs on a worker; nothing waits for it here
    rig.restore_points.takeFirst()(std::unexpected(QStringLiteral("System Restore is off")));
    QCOMPARE(rig.asked.last(), UnattendedPromptKind::RestorePointFailed);
    QVERIFY(!result.has_value());
    rig.answer(UnattendedPromptChoice::Accept);  // continue without one
    QVERIFY(result.has_value());
    QCOMPARE(result->outcome, UnattendedStartOutcome::Started);
    QVERIFY(!result->restore_point_created);
    QVERIFY(result->notice.contains(QStringLiteral("System Restore is off")));
}

void AiUnattendedSessionTests::asyncStartRefusesASecondStartAndForgetsAbandonedAnswers() {
    AsyncRig rig;
    auto session = rig.makeSession();
    int first = 0;
    session->beginAsync(QStringLiteral("chat-1"), {}, [&first](const UnattendedStart&) {
        ++first;
    });
    std::optional<UnattendedStart> second;
    session->beginAsync(QStringLiteral("chat-1"), {}, [&second](const UnattendedStart& start) {
        second = start;
    });
    QVERIFY(second.has_value());
    QCOMPARE(second->outcome, UnattendedStartOutcome::NotConfigured);
    QCOMPARE(first, 0);
    // The blocking form is refused too while a start is under way.
    const UnattendedStart blocking = session->begin(QStringLiteral("chat-1"));
    QCOMPARE(blocking.outcome, UnattendedStartOutcome::NotConfigured);
    // An answer that arrives after the session is gone does nothing.
    UnattendedPromptAnswer stale = rig.answers.takeFirst();
    session.reset();
    stale(UnattendedPromptChoice::Accept);
    QCOMPARE(first, 0);
}

// Canceled (the technician left Unattended, the chat closed) or destroyed while a question is
// open or the restore point is being made: done never comes, the prompt is closed, a helper the
// start acquired is let go, and an answer arriving later does nothing.
void AiUnattendedSessionTests::aCancelledOrDestroyedStartNeverAnswers() {
    AsyncRig rig;
    auto session = rig.makeSession();
    int answered = 0;
    const auto count = [&answered](const UnattendedStart&) {
        ++answered;
    };
    session->beginAsync(QStringLiteral("chat-1"), {}, count);
    const UnattendedPromptAnswer stale = rig.answers.takeFirst();
    session->cancelStart();
    QCOMPARE(answered, 0);
    QCOMPARE(rig.closed, 1);
    QVERIFY(!session->isStarting());
    stale(UnattendedPromptChoice::Accept);
    QCOMPARE(answered, 0);
    QCOMPARE(rig.asked.size(), 1);  // no restore-point question followed the stale answer
    // Canceled while the restore point is being made: the helper it acquired is let go.
    session->beginAsync(QStringLiteral("chat-1"), {}, count);
    rig.answer(UnattendedPromptChoice::Accept);
    rig.answer(UnattendedPromptChoice::Accept);
    QCOMPARE(rig.restore_points.size(), 1);
    const int releases = rig.helper.releases;
    session->end(UnattendedSessionEnd::LeftUnattended);
    QCOMPARE(rig.helper.releases, releases + 1);
    rig.restore_points.takeFirst()(std::expected<void, QString>{});
    QCOMPARE(answered, 0);
    QVERIFY(!session->isActive());
    // Destroyed with the danger question open: never answers, the prompt is closed.
    session->beginAsync(QStringLiteral("chat-1"), {}, count);
    const UnattendedPromptAnswer orphan = rig.answers.takeLast();
    const int closed = rig.closed;
    session.reset();
    QCOMPARE(rig.closed, closed + 1);
    orphan(UnattendedPromptChoice::Accept);
    QCOMPARE(answered, 0);
}

// A workflow run's package steps are named in the danger question, async and blocking alike.
void AiUnattendedSessionTests::theDangerQuestionNamesTheListedWork() {
    const QStringList listed{QStringLiteral("Install 7-Zip"), QStringLiteral("Update Chrome")};
    QCOMPARE(UnattendedSession::dangerPrompt(QStringList{}).body,
             UnattendedSession::dangerPrompt().body);
    AsyncRig rig;
    const auto session = rig.makeSession();
    session->beginAsync(QStringLiteral("chat-1"), listed, [](const UnattendedStart&) {});
    QCOMPARE(rig.prompts.size(), 1);
    QVERIFY(rig.prompts.front().body.contains(QStringLiteral("- Install 7-Zip")));
    QVERIFY(rig.prompts.front().body.contains(QStringLiteral("- Update Chrome")));
    FakeHelper helper;
    QList<UnattendedPrompt> shown;
    sak::ai::UnattendedSessionSeams seams;
    seams.prompt = [&shown](const UnattendedPrompt& prompt) {
        shown.append(prompt);
        return UnattendedPromptChoice::Cancel;
    };
    seams.create_restore_point = []() {
        return std::expected<void, QString>{};
    };
    seams.elevation = std::make_unique<FakeHold>(&helper, true);
    seams.refresh_timer = false;
    UnattendedSession blocking(std::move(seams));
    QCOMPARE(blocking.begin(QStringLiteral("chat-2"), listed).outcome,
             UnattendedStartOutcome::Declined);
    QCOMPARE(shown.size(), 1);
    QVERIFY(shown.front().body.contains(QStringLiteral("- Update Chrome")));
}

// The host's restore point runs on a pool thread and lands on the owner's thread; destroying the
// worker while the maker runs waits for it (joined at shutdown) and drops its outcome.
void AiUnattendedSessionTests::restorePointWorkerDeliversAndIsJoinedOnShutdown() {
    QSemaphore gate;
    std::atomic<int> made{0};
    auto worker = std::make_unique<UnattendedRestorePointWorker>(
        [&gate, &made]() -> std::expected<void, QString> {
            gate.acquire();
            ++made;
            return {};
        });
    const auto seam = worker->seam();
    std::optional<std::expected<void, QString>> delivered;
    seam([&delivered](const std::expected<void, QString>& outcome) { delivered = outcome; });
    QVERIFY(worker->isRunning());
    QVERIFY(!delivered.has_value());
    gate.release();
    QTRY_VERIFY(delivered.has_value());
    QVERIFY(delivered->has_value());
    std::optional<std::expected<void, QString>> late;
    seam([&late](const std::expected<void, QString>& outcome) { late = outcome; });
    QVERIFY(worker->isRunning());
    constexpr auto kOpenAfter = std::chrono::milliseconds(50);
    std::thread opener([&gate, kOpenAfter]() {
        std::this_thread::sleep_for(kOpenAfter);
        gate.release();
    });
    worker.reset();  // waits for the running maker
    opener.join();
    QCOMPARE(made.load(), 2);
    QTest::qWait(static_cast<int>(kOpenAfter.count()));
    QVERIFY(!late.has_value());
    std::optional<std::expected<void, QString>> after;
    seam([&after](const std::expected<void, QString>& outcome) { after = outcome; });
    QVERIFY(after.has_value() && !after->has_value());
}


// The close prompt names a restore point Windows is making, with the note why S.A.K. waits for it,
// only while the maker runs; a worker destroyed mid-run joins it and leaves nothing registered.
void AiUnattendedSessionTests::restorePointWorker_isARunningOperationWhileItRuns() {
    const QString name = QStringLiteral("Making a restore point");
    QSemaphore gate;
    auto worker =
        std::make_unique<UnattendedRestorePointWorker>([&gate]() -> std::expected<void, QString> {
            gate.acquire();
            return {};
        });
    // A failed check returns with the maker still waiting on the gate: opened here, before the
    // worker (destroyed after this guard) joins the maker, so a failure reports instead of hanging.
    constexpr int kMakerRuns = 2;
    const auto open_gate = qScopeGuard([&gate] { gate.release(kMakerRuns); });
    registerRestorePointAsRunningOperation(*worker);
    QVERIFY(!sak::RunningOperations::runningNames().contains(name));
    const auto seam = worker->seam();
    std::optional<std::expected<void, QString>> delivered;
    seam([&delivered](const std::expected<void, QString>& outcome) { delivered = outcome; });
    QTRY_VERIFY(sak::RunningOperations::runningNames().contains(name));
    QVERIFY(sak::RunningOperations::cannotStopNotes().contains(
        QStringLiteral("Windows is making a restore point (up to 2 minutes). S.A.K. closes as soon "
                       "as it is done.")));
    gate.release();
    QTRY_VERIFY(delivered.has_value());
    QTRY_VERIFY(!sak::RunningOperations::runningNames().contains(name));
    QVERIFY(sak::RunningOperations::cannotStopNotes().isEmpty());
    // Destroyed while the maker runs: joined, and the entry goes with the worker.
    seam([](const std::expected<void, QString>&) {});
    QTRY_VERIFY(sak::RunningOperations::runningNames().contains(name));
    constexpr auto kOpenAfter = std::chrono::milliseconds(50);
    std::thread opener([&gate, kOpenAfter]() {
        std::this_thread::sleep_for(kOpenAfter);
        gate.release();
    });
    worker.reset();
    opener.join();
    QVERIFY(!sak::RunningOperations::runningNames().contains(name));
}

QTEST_GUILESS_MAIN(AiUnattendedSessionTests)
#include "test_ai_unattended_session.moc"
