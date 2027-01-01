// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// run_powershell, run_cmd and run_process as the headless command family the tool runner runs.
// What prepare() tells the judge and the card is the chat path's own plan (the guard's block and
// approval reason, the policy request, obfuscation, the display-safe preview); an administrator
// call with no elevated helper is refused plainly; one harmless PowerShell command runs end to
// end through AiFamilyToolRunner and streams its output; and a Stop while a command sleeps
// settles the call Interrupted promptly, with the command's process gone. Nothing here elevates,
// queries a drive, touches the network or changes the PC.

#include "sak/ai/ai_command_tool_planner.h"
#include "sak/ai/ai_lease_manager.h"
#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/ai/tools/ai_command_tool_handler.h"
#include "sak/ai/tools/ai_family_tool_runner.h"
#include "sak/program_integrity.h"

#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QtTest/QtTest>

#include <memory>
#include <mutex>
#include <optional>

#include <windows.h>

using namespace sak::ai;

namespace {

/// The first PowerShell on a freshly booted CI runner has taken over 20 s to print one line
/// (test_ai_execution_broker); none of these cases is about start-up time.
constexpr int kCommandSettleMs = 90'000;
/// How long a stopped command's call may take to settle: the job polls the token every 150 ms
/// and the broker kills the command's Job at once.
constexpr int kStopSettleMs = 15'000;
/// How long the stopped command's process may take to be gone once its call settled.
constexpr DWORD kProcessGoneMs = 5000;

constexpr QLatin1StringView kPowerShell{"run_powershell"};

AiToolCallContext contextFor(AiToolPolicy policy) {
    AiToolCallContext context;
    context.access_mode = AiAccessMode::AssistedFullAccess;
    context.session_policy = policy;
    context.user_message = QStringLiteral("check this PC");
    return context;
}

QJsonObject commandArguments(const QString& command) {
    return QJsonObject{{QStringLiteral("command"), command}};
}

AiToolRunRequest runRequest(const QString& call_id,
                            const QJsonObject& arguments,
                            AiToolPolicy policy) {
    AiToolRunRequest request;
    request.call.call_id = call_id;
    request.call.name = kPowerShell;
    request.call.arguments_json =
        QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact));
    request.item_id = QStringLiteral("item_%1").arg(call_id);
    request.context = contextFor(policy);
    return request;
}

QJsonObject outputJson(const AiToolSettlement& settlement) {
    return QJsonDocument::fromJson(settlement.output.output.toUtf8()).object();
}

/// What the family's command recorder saw, written on the runner's worker.
struct RecordedCommands {
    std::mutex mutex;
    QStringList previews;
    QList<QJsonObject> results;
};

/// Opens the command's own process from the PID it prints, so the test can prove it is gone. The
/// handle can terminate it, so a failing run does not leak a sleeping PowerShell.
class CommandProcessWatch {
public:
    CommandProcessWatch() = default;
    CommandProcessWatch(const CommandProcessWatch&) = delete;
    CommandProcessWatch& operator=(const CommandProcessWatch&) = delete;
    CommandProcessWatch(CommandProcessWatch&&) = delete;
    CommandProcessWatch& operator=(CommandProcessWatch&&) = delete;
    ~CommandProcessWatch() {
        if (m_handle != nullptr) {
            TerminateProcess(m_handle, 1);
            CloseHandle(m_handle);
        }
    }

    void capture(const QString& text) {
        static const QRegularExpression kPid(QStringLiteral(R"(SAKPID:(\d+))"));
        const QRegularExpressionMatch match = kPid.match(text);
        if (m_handle != nullptr || !match.hasMatch()) {
            return;
        }
        m_handle = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE,
                               FALSE,
                               static_cast<DWORD>(match.captured(1).toULong()));
    }
    [[nodiscard]] bool opened() const { return m_handle != nullptr; }
    [[nodiscard]] bool goneWithin(DWORD timeout_ms) const {
        return WaitForSingleObject(m_handle, timeout_ms) == WAIT_OBJECT_0;
    }

private:
    HANDLE m_handle{nullptr};
};

}  // namespace

class TestAiCommandToolHandler : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // Every program that can reach an elevation records its own file first, as the app does
    // (test_program_integrity: everyProgramThatCanElevateRecordsItself).
    void initTestCase() { sak::program_integrity::captureRunningImageIdentity(); }

    void namesTheThreeCommandTools() {
        const AiCommandToolHandler handler;
        QCOMPARE(handler.toolNames(),
                 (QStringList{
                     QString(kPowerShell),
                     QStringLiteral("run_cmd"),
                     QStringLiteral("run_process"),
                 }));
    }

    void policyRequestIsThePlannersOwn() {
        const AiCommandToolHandler handler;
        const QList<QPair<QString, QJsonObject>> calls = {
            {QString(kPowerShell), commandArguments(QStringLiteral("Get-Date"))},
            {QStringLiteral("run_cmd"), commandArguments(QStringLiteral("ver"))},
            {QString(kPowerShell),
             QJsonObject{
                 {QStringLiteral("command"), QStringLiteral("Get-Service")},
                 {QStringLiteral("requires_admin"), true},
             }},
        };
        for (const auto& [tool_name, arguments] : calls) {
            const AiToolCallRequest expected =
                AiCommandToolPlanner::buildPlan(tool_name, arguments, AiToolPolicy::ReadOnlyPc)
                    .policy_request;
            const AiToolCallRequest request = handler.policyRequest(tool_name, arguments);
            QCOMPARE(request.tool_name, expected.tool_name);
            QCOMPARE(request.operation, expected.operation);
            QCOMPARE(request.command_preview, expected.command_preview);
            QCOMPARE(request.requires_admin, expected.requires_admin);
        }
    }

    void prepareRefusesAGuardBlockedCommand() {
        const AiCommandToolHandler handler;
        const AiToolCallContext context = contextFor(AiToolPolicy::MutatingRequiresLease);
        const QJsonObject arguments =
            commandArguments(QStringLiteral("Get-Content 'C:\\Program Files\\App\\tool.exe'"));
        const AiCommandToolPlan plan =
            AiCommandToolPlanner::buildPlan(kPowerShell, arguments, context.session_policy);
        QVERIFY(!plan.guard_block_error.isEmpty());
        AiToolPreparation preparation;
        handler.prepare(kPowerShell, arguments, context, &preparation);
        QCOMPARE(preparation.refusal, plan.guard_block_error);
        QCOMPARE(preparation.query.guard_block_error, plan.guard_block_error);
        QCOMPARE(preparation.subject.kind, QStringLiteral("command"));
    }

    void prepareCarriesTheApprovalReasonAndTheDisplayPreview() {
        const AiCommandToolHandler handler;
        const AiToolCallContext context = contextFor(AiToolPolicy::MutatingRequiresLease);
        const QJsonObject arguments = commandArguments(
            QStringLiteral("Start-Process 'C:/x/data/temp/chocolatey/pkg/1.0/setup.exe' -Wait"));
        const AiCommandToolPlan plan =
            AiCommandToolPlanner::buildPlan(kPowerShell, arguments, context.session_policy);
        QVERIFY(!plan.guard_approval_reason.isEmpty());
        AiToolPreparation preparation;
        handler.prepare(kPowerShell, arguments, context, &preparation);
        QVERIFY(preparation.refusal.isEmpty());
        QCOMPARE(preparation.query.guard_approval_reason, plan.guard_approval_reason);
        // A literal Start-Process names its program, so it is not indirection: the sensitive
        // installer run is judged by the approval reason above, not refused as uninspectable.
        QVERIFY(!preparation.query.obfuscated);
        QCOMPARE(preparation.subject.kind, QStringLiteral("command"));
        QCOMPARE(preparation.subject.command, std::optional<QString>(plan.display_preview));
        QCOMPARE(preparation.subject.tool_name, std::optional<QString>(QString(kPowerShell)));
    }

    // A Workflows step's shell call: a field the shell does not use is not read, and an output
    // budget must be a positive whole number (it is clamped to the broker's ceiling).
    void stepFieldsAreReadOrRefusedPlainly() {
        const AiCommandToolHandler handler(AiCommandToolHandler::Services{});
        AiToolPreparation fits;
        handler.prepare(kPowerShell,
                        QJsonObject{
                            {QStringLiteral("command"), QStringLiteral("Get-Date")},
                            {QStringLiteral("operation"), QStringLiteral("run")},
                            {QStringLiteral("max_output_bytes"), 1e12},
                        },
                        contextFor(AiToolPolicy::ReadOnlyPc),
                        &fits);
        QVERIFY2(fits.refusal.isEmpty(), qPrintable(fits.refusal));
        AiToolPreparation refused;
        handler.prepare(kPowerShell,
                        QJsonObject{
                            {QStringLiteral("command"), QStringLiteral("Get-Date")},
                            {QStringLiteral("max_output_bytes"), QStringLiteral("lots")},
                        },
                        contextFor(AiToolPolicy::ReadOnlyPc),
                        &refused);
        QVERIFY(refused.refusal.contains(QStringLiteral("max_output_bytes")));
    }

    // The provenance check hashes the text the shell runs: run_powershell's and run_cmd's own
    // command, exactly as the call gave it. A direct process launch has no single command text,
    // so none is set and no provenance can be honored for it. prepare() never sets provenance:
    // only the Workflows host does, for a compiled-in built-in step.
    void prepareCarriesTheExactCommandTextOfTheShellsOnly() {
        const AiCommandToolHandler handler;
        const AiToolCallContext context = contextFor(AiToolPolicy::MutatingRequiresLease);
        const QList<QPair<QString, QString>> shells{
            {QString(kPowerShell), QStringLiteral("Get-Date")},
            {QStringLiteral("run_cmd"), QStringLiteral("ver")},
        };
        for (const auto& [tool_name, command] : shells) {
            AiToolPreparation preparation;
            handler.prepare(tool_name, commandArguments(command), context, &preparation);
            QVERIFY2(preparation.refusal.isEmpty(), qPrintable(preparation.refusal));
            QCOMPARE(preparation.query.command_text, command);
            QVERIFY(!preparation.query.provenance.built_in_pinned);
        }
        AiToolPreparation process;
        handler.prepare(QStringLiteral("run_process"),
                        QJsonObject{{QStringLiteral("program"),
                                     QStringLiteral("C:\\Windows\\System32\\whoami.exe")}},
                        context,
                        &process);
        QVERIFY(process.query.command_text.isEmpty());
        QVERIFY(!process.query.provenance.built_in_pinned);
    }

    // The chat's own runner: a call prepared for the chat never carries provenance, whatever it
    // runs, so the engine never skips its obfuscation check.
    void aChatCallNeverCarriesProvenance() {
        AiFamilyToolRunner runner;
        QVERIFY(runner.addHandler(std::make_shared<AiCommandToolHandler>()));
        const AiToolRunRequest request =
            runRequest(QStringLiteral("p1"),
                       commandArguments(QStringLiteral("$tool = 'whoami.exe'; & $tool")),
                       AiToolPolicy::MutatingRequiresLease);
        const AiToolPreparation preparation = runner.prepare(request.call, request.context);
        QVERIFY(preparation.query.obfuscated);
        QCOMPARE(preparation.query.command_text, QStringLiteral("$tool = 'whoami.exe'; & $tool"));
        QVERIFY(!preparation.query.provenance.built_in_pinned);
        QVERIFY(preparation.query.provenance.manifest_sha256.isEmpty());
        QVERIFY(preparation.query.provenance.command_sha256.isEmpty());
    }

    // What the shell is given to run is query.command_text byte for byte: PowerShell prints the
    // code of every character of the command line argument it received, and the trailing space
    // the call carries is part of both. A pin checked against a trimmed or rewritten text could
    // vouch for a different command.
    void theExecutedCommandIsTheCommandTextByteForByte() {
        const AiCommandToolHandler handler(AiCommandToolHandler::Services{});
        const AiToolCallContext context = contextFor(AiToolPolicy::MutatingRequiresLease);
        const QString command = QStringLiteral(
            "$a = [Environment]::GetCommandLineArgs(); "
            "($a[$a.Length - 1].ToCharArray() | ForEach-Object { [int]$_ }) -join ',' ");
        AiToolPreparation preparation;
        handler.prepare(kPowerShell, commandArguments(command), context, &preparation);
        QVERIFY2(preparation.refusal.isEmpty(), qPrintable(preparation.refusal));
        const QJsonObject result = handler.execute(
            kPowerShell, context, commandArguments(command), AiToolPolicyDecision{});
        QVERIFY2(result.value(QStringLiteral("success")).toBool(false),
                 qPrintable(QString::fromUtf8(QJsonDocument(result).toJson())));
        const QStringList codes =
            result.value(QStringLiteral("stdout")).toString().trimmed().split(QLatin1Char(','));
        QString ran;
        for (const QString& code : codes) {
            ran.append(QChar(static_cast<char16_t>(code.toUShort())));
        }
        QCOMPARE(ran, preparation.query.command_text);
        QCOMPARE(preparation.query.command_text, command);
    }

    void prepareMarksAnObfuscatedCommand() {
        const AiCommandToolHandler handler;
        const AiToolCallContext context = contextFor(AiToolPolicy::MutatingRequiresLease);
        AiToolPreparation preparation;
        handler.prepare(kPowerShell,
                        commandArguments(QStringLiteral("powershell -EncodedCommand SQBFAFgA")),
                        context,
                        &preparation);
        QVERIFY(preparation.query.obfuscated);
    }

    // Unattended's refusal of a hidden command rests on the family's prepare(): the runner's own
    // prepare() fills the policy, and the command family adds the obfuscated flag, which the
    // judge refuses in Unattended. A computed Start-Process is hidden; a literal one is not.
    void unattendedRefusesAnObfuscatedCommandThroughTheRunner() {
        AiFamilyToolRunner runner;
        QVERIFY(runner.addHandler(std::make_shared<AiCommandToolHandler>()));
        AiPermissionSessionState state;
        state.unattended_confirmed = true;
        state.lease_manager_available = true;
        for (const QString& command : {QStringLiteral("powershell -EncodedCommand SQBFAFgA"),
                                       QStringLiteral("Start-Process $p -Wait")}) {
            const AiToolRunRequest request = runRequest(QStringLiteral("o1"),
                                                        commandArguments(command),
                                                        AiToolPolicy::MutatingRequiresLease);
            const AiToolPreparation preparation = runner.prepare(request.call, request.context);
            QVERIFY2(preparation.refusal.isEmpty(), qPrintable(preparation.refusal));
            QVERIFY2(preparation.query.obfuscated, qPrintable(command));
            const AiPermissionJudgement judgement = AiPermissionEngine::judge(
                preparation.query, AiAccessMode::UnattendedFullAccess, state);
            QCOMPARE(judgement.verdict, AiPermissionVerdict::Deny);
        }
        const AiToolRunRequest literal =
            runRequest(QStringLiteral("o2"),
                       commandArguments(QStringLiteral("Start-Process 'C:/x/tool.exe' -Wait")),
                       AiToolPolicy::MutatingRequiresLease);
        QVERIFY(!runner.prepare(literal.call, literal.context).query.obfuscated);
    }

    void theRunnersCardShowsTheDisplayPreview() {
        // A line feed in a shell command is rendered visibly to the approver, where the runner's
        // own subject would carry the raw preview the policy reads.
        AiFamilyToolRunner runner;
        QVERIFY(runner.addHandler(std::make_shared<AiCommandToolHandler>()));
        const QJsonObject arguments =
            commandArguments(QStringLiteral("Write-Output before\nafter"));
        const AiToolRunRequest request =
            runRequest(QStringLiteral("p1"), arguments, AiToolPolicy::ReadOnlyPc);
        const AiToolPreparation preparation = runner.prepare(request.call, request.context);
        QVERIFY2(preparation.refusal.isEmpty(), qPrintable(preparation.refusal));
        QCOMPARE(preparation.subject.command,
                 std::optional<QString>(QStringLiteral("Write-Output before<LF>after")));
        QCOMPARE(preparation.subject.kind, QStringLiteral("command"));
        QVERIFY(preparation.mutating);
    }

    void elevatedCmdIsRefusedBeforeItIsJudged() {
        const AiCommandToolHandler handler;
        AiToolPreparation preparation;
        handler.prepare(QStringLiteral("run_cmd"),
                        QJsonObject{
                            {QStringLiteral("command"), QStringLiteral("ver")},
                            {QStringLiteral("requires_admin"), true},
                        },
                        contextFor(AiToolPolicy::MutatingRequiresLease),
                        &preparation);
        QVERIFY2(preparation.refusal.contains(QStringLiteral("Elevated cmd.exe launch")),
                 qPrintable(preparation.refusal));
    }

    void elevatedCallWithoutAnElevationBrokerIsRefused() {
        const auto recorded = std::make_shared<RecordedCommands>();
        const AiCommandToolHandler handler(AiCommandToolHandler::Services{
            .elevation = nullptr,
            .record_command =
                [recorded](const AiToolCallContext&, const QString& preview, const QJsonObject&) {
                    const std::scoped_lock lock(recorded->mutex);
                    recorded->previews.append(preview);
                },
            .elevation_holds = {},
        });
        const QJsonObject result =
            handler.execute(kPowerShell,
                            contextFor(AiToolPolicy::MutatingRequiresLease),
                            QJsonObject{
                                {QStringLiteral("command"), QStringLiteral("Get-Service")},
                                {QStringLiteral("requires_admin"), true},
                            },
                            AiToolPolicyDecision{});
        QVERIFY(!result.value(QStringLiteral("success")).toBool(true));
        QVERIFY(result.value(QStringLiteral("elevated")).toBool(false));
        const QString error = result.value(QStringLiteral("error_message")).toString();
        QVERIFY2(error.contains(QStringLiteral("No elevated helper")), qPrintable(error));
        // Nothing ran, so nothing is recorded.
        const std::scoped_lock lock(recorded->mutex);
        QVERIFY(recorded->previews.isEmpty());
    }

    void aHarmlessCommandRunsThroughTheRunner() {
        const auto recorded = std::make_shared<RecordedCommands>();
        AiFamilyToolRunner runner;
        QVERIFY(
            runner.addHandler(std::make_shared<AiCommandToolHandler>(AiCommandToolHandler::Services{
                .elevation = nullptr,
                .record_command =
                    [recorded](const AiToolCallContext&,
                               const QString& preview,
                               const QJsonObject& result_json) {
                        const std::scoped_lock lock(recorded->mutex);
                        recorded->previews.append(preview);
                        recorded->results.append(result_json);
                    },
                .elevation_holds = {},
            })));
        QList<AiToolSettlement> settled;
        QString streamed;
        connect(&runner,
                &IAiToolRunner::settled,
                this,
                [&settled](const AiToolSettlement& settlement) { settled.append(settlement); });
        connect(&runner,
                &IAiToolRunner::outputDelta,
                this,
                [&streamed](const QString&, const QString& text) { streamed += text; });
        const QString command = QStringLiteral("Write-Output 'sak-h3-ok'");
        const AiToolRunRequest request =
            runRequest(QStringLiteral("c1"), commandArguments(command), AiToolPolicy::ReadOnlyPc);
        QVERIFY(runner.prepare(request.call, request.context).refusal.isEmpty());
        QVERIFY(runner.run(request));
        QTRY_COMPARE_WITH_TIMEOUT(settled.size(), 1, kCommandSettleMs);

        const AiToolSettlement& settlement = settled.first();
        QCOMPARE(settlement.kind, AiToolSettlementKind::Output);
        QVERIFY2(!settlement.tool_reported_failure, qPrintable(settlement.output.output));
        QCOMPARE(settlement.exit_code, std::optional<qint64>(0));
        const QJsonObject result = outputJson(settlement);
        QCOMPARE(result.value(QStringLiteral("stdout")).toString().trimmed(),
                 QStringLiteral("sak-h3-ok"));
        QCOMPARE(result.value(QStringLiteral("preview")).toString(), command);
        QVERIFY(result.value(QStringLiteral("command_id"))
                    .toString()
                    .startsWith(QString(AiCommandToolHandler::kCommandIdPrefix)));
        QTRY_VERIFY_WITH_TIMEOUT(streamed.contains(QStringLiteral("sak-h3-ok")), kStopSettleMs);

        const std::scoped_lock lock(recorded->mutex);
        QCOMPARE(recorded->previews, QStringList{command});
        QCOMPARE(recorded->results.first().value(QStringLiteral("command_id")).toString(),
                 result.value(QStringLiteral("command_id")).toString());
    }

    // A command that runs to its end succeeds whatever its exit code; the code is its answer.
    void aNonzeroExitCodeIsTheCommandsAnswerNotAToolFailure() {
        const AiCommandToolHandler handler(AiCommandToolHandler::Services{});
        const QJsonObject result =
            handler.execute(kPowerShell,
                            contextFor(AiToolPolicy::MutatingRequiresLease),
                            QJsonObject{{QStringLiteral("command"), QStringLiteral("exit 3")}},
                            AiToolPolicyDecision{});
        QVERIFY2(result.value(QStringLiteral("success")).toBool(false),
                 qPrintable(QString::fromUtf8(QJsonDocument(result).toJson())));
        QCOMPARE(result.value(QStringLiteral("exit_code")).toInt(), 3);
    }

    void aStopEndsARunningCommandPromptly() {
        AiLeaseManager leases;
        AiFamilyToolRunner runner;
        runner.setLeaseManager(&leases);
        QVERIFY(runner.addHandler(std::make_shared<AiCommandToolHandler>()));
        QList<AiToolSettlement> settled;
        CommandProcessWatch watch;
        connect(&runner,
                &IAiToolRunner::settled,
                this,
                [&settled](const AiToolSettlement& settlement) { settled.append(settlement); });
        connect(&runner,
                &IAiToolRunner::outputDelta,
                this,
                [&watch](const QString&, const QString& text) { watch.capture(text); });
        const AiToolRunRequest request =
            runRequest(QStringLiteral("c1"),
                       commandArguments(
                           QStringLiteral("Write-Output \"SAKPID:$PID\"; Start-Sleep -Seconds 30")),
                       AiToolPolicy::MutatingRequiresLease);
        QVERIFY(runner.run(request));
        // The command has printed its PID, so it is now sleeping.
        QTRY_VERIFY_WITH_TIMEOUT(watch.opened(), kCommandSettleMs);
        QVERIFY(settled.isEmpty());

        QElapsedTimer since_stop;
        since_stop.start();
        QVERIFY(runner.cancel(QStringLiteral("c1"), QString(kAiToolInterruptedByStop)));
        QTRY_COMPARE_WITH_TIMEOUT(settled.size(), 1, kStopSettleMs);
        QVERIFY(since_stop.elapsed() < kStopSettleMs);
        QVERIFY(watch.goneWithin(kProcessGoneMs));

        const AiToolSettlement& settlement = settled.first();
        QCOMPARE(settlement.kind, AiToolSettlementKind::Interrupted);
        QVERIFY(settlement.started);
        QVERIFY(settlement.mutating);
        QCOMPARE(settlement.failure_reason, QString(kAiToolInterruptedByStop));
        const QJsonObject partial =
            outputJson(settlement).value(QStringLiteral("partial_result")).toObject();
        QVERIFY2(partial.value(QStringLiteral("cancelled")).toBool(false),
                 qPrintable(settlement.output.output));
        QVERIFY(!partial.value(QStringLiteral("success")).toBool(true));
        // The broker's own cancel ended it: the command's result, with what it printed before the
        // Stop. An abandoned job (the stop never reached the command, the job was torn down at
        // its end) has no output and says it did not end in time.
        QVERIFY2(
            partial.value(QStringLiteral("stdout")).toString().contains(QStringLiteral("SAKPID:")),
            qPrintable(settlement.output.output));
        QVERIFY2(!partial.value(QStringLiteral("error_message"))
                      .toString()
                      .contains(QStringLiteral("did not end in time")),
                 qPrintable(settlement.output.output));
    }
};

QTEST_GUILESS_MAIN(TestAiCommandToolHandler)
#include "test_ai_command_tool_handler.moc"
