// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_workflow_powershell_tool_runner.h"

#include <QtTest/QtTest>

namespace {

sak::ai::AiCommandResult successfulCommandResult() {
    sak::ai::AiCommandResult result;
    result.started = true;
    result.exit_code = 0;
    return result;
}

sak::ai::AiCommandResult crashedCommandResult() {
    sak::ai::AiCommandResult result = successfulCommandResult();
    result.exit_status = 1;
    return result;
}

sak::ai::AiCommandResult timedOutCommandResult() {
    sak::ai::AiCommandResult result = successfulCommandResult();
    result.timed_out = true;
    return result;
}

}  // namespace

class AiWorkflowPowerShellToolRunnerTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void rejectsMissingCommand();
    void requiresExecutor();
    void guardBlocksBadPowerShell();
    void previewCannotBypassBroadRegistryGuard();
    void sensitiveCommandRequiresConfirmation();
    void successfulRunRecordsRedactedCommand();
    void clampsCallerControlledOutputCap();
};

void AiWorkflowPowerShellToolRunnerTests::rejectsMissingCommand() {
    const QJsonObject result = sak::ai::AiWorkflowPowerShellToolRunner::run(QJsonObject{}, {}, {});

    QCOMPARE(result.size(), 2);
    QVERIFY(result.value(QStringLiteral("success")).isBool());
    QCOMPARE(result.value(QStringLiteral("success")).toBool(true), false);
    QVERIFY(result.value(QStringLiteral("error_message")).isString());
    QCOMPARE(result.value(QStringLiteral("error_message")).toString(),
             QStringLiteral("Workflow PowerShell phase requires explicit arguments.command"));
}

void AiWorkflowPowerShellToolRunnerTests::requiresExecutor() {
    sak::ai::AiWorkflowPowerShellToolCallbacks callbacks;
    callbacks.allocate_command_id = [] {
        return QStringLiteral("cmd_test");
    };

    const QJsonObject result = sak::ai::AiWorkflowPowerShellToolRunner::run(
        QJsonObject{{QStringLiteral("command"), QStringLiteral("Write-Output ok")}}, {}, callbacks);

    QCOMPARE(result.value(QStringLiteral("success")).toBool(true), false);
    QCOMPARE(result.value(QStringLiteral("error_message")).toString(),
             QStringLiteral("Workflow PowerShell executor is not configured"));

    // Sibling arm of the same two-check validator: a missing command-id allocator must refuse
    // with its own message. No test covered it, so deleting that check left the suite green
    // while a caller without an allocator would invoke an empty std::function.
    sak::ai::AiWorkflowPowerShellToolCallbacks no_allocator;
    no_allocator.execute_powershell = [](const sak::ai::AiCommandRequest&, const QString&) {
        return successfulCommandResult();
    };
    const QJsonObject allocator_result = sak::ai::AiWorkflowPowerShellToolRunner::run(
        QJsonObject{{QStringLiteral("command"), QStringLiteral("Write-Output ok")}},
        {},
        no_allocator);
    QCOMPARE(allocator_result.value(QStringLiteral("success")).toBool(true), false);
    QCOMPARE(allocator_result.value(QStringLiteral("error_message")).toString(),
             QStringLiteral("Workflow PowerShell command-id allocator is not configured"));
}

void AiWorkflowPowerShellToolRunnerTests::guardBlocksBadPowerShell() {
    sak::ai::AiWorkflowPowerShellToolCallbacks callbacks;
    callbacks.allocate_command_id = [] {
        return QStringLiteral("cmd_guard");
    };
    bool executed = false;
    callbacks.execute_powershell = [&executed](const sak::ai::AiCommandRequest&, const QString&) {
        executed = true;
        return successfulCommandResult();
    };

    const QJsonObject result = sak::ai::AiWorkflowPowerShellToolRunner::run(
        QJsonObject{{QStringLiteral("command"), QStringLiteral("$pid=1")}}, {}, callbacks);

    // A blocked command must be refused BEFORE the executor, and with the $PID guard's own
    // text: commandGuardBlockError has four arms that all return a non-empty string, so
    // "some error came back" does not prove this guard fired.
    QVERIFY(!executed);
    QCOMPARE(result.value(QStringLiteral("success")).toBool(true), false);
    QCOMPARE(result.value(QStringLiteral("error_message")).toString(),
             QStringLiteral("Blocked PowerShell $PID mutation. $PID is a read-only automatic "
                            "variable; use a different variable such as $processId or "
                            "$windowProcessId."));
}

void AiWorkflowPowerShellToolRunnerTests::previewCannotBypassBroadRegistryGuard() {
    sak::ai::AiWorkflowPowerShellToolCallbacks callbacks;
    callbacks.allocate_command_id = [] {
        return QStringLiteral("cmd_registry_guard");
    };
    bool executed = false;
    callbacks.execute_powershell = [&executed](const sak::ai::AiCommandRequest&, const QString&) {
        executed = true;
        return successfulCommandResult();
    };
    const QString preview = QStringLiteral(
        "Inspect HKLM:\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall safely");
    const QJsonObject result = sak::ai::AiWorkflowPowerShellToolRunner::run(
        QJsonObject{
            {QStringLiteral("command"), QStringLiteral("Get-ChildItem HKLM:\\Software -Recurse")}},
        preview,
        callbacks);

    QVERIFY(!executed);
    QCOMPARE(result.value(QStringLiteral("success")).toBool(true), false);
    QCOMPARE(result.value(QStringLiteral("error_message")).toString(),
             QStringLiteral("Blocked broad recursive registry scan. Query exact uninstall/vendor "
                            "keys instead and cap output with Select-Object -First."));
}

void AiWorkflowPowerShellToolRunnerTests::sensitiveCommandRequiresConfirmation() {
    sak::ai::AiWorkflowPowerShellToolCallbacks callbacks;
    callbacks.allocate_command_id = [] {
        return QStringLiteral("cmd_sensitive");
    };
    callbacks.execute_powershell = [](const sak::ai::AiCommandRequest&, const QString&) {
        return successfulCommandResult();
    };

    const QJsonObject result = sak::ai::AiWorkflowPowerShellToolRunner::run(
        QJsonObject{{QStringLiteral("command"),
                     QStringLiteral("Start-Process "
                                    "'$env:ChocolateyInstall\\cache\\pkg\\1.0\\setup.exe'")}},
        {},
        callbacks);

    QCOMPARE(result.value(QStringLiteral("success")).toBool(true), false);
    QCOMPARE(result.value(QStringLiteral("error_message")).toString(),
             QStringLiteral("Sensitive workflow command confirmation callback is not configured"));

    // The refusal above only proves the "no callback" arm. With a callback wired the decision
    // must be HONORED, and the prompt must carry the reason plus the real command (the preview
    // is caller-controlled and can differ from what actually runs).
    const QString sensitive_command =
        QStringLiteral("Start-Process '$env:ChocolateyInstall\\cache\\pkg\\1.0\\setup.exe'");
    bool executed = false;
    QString seen_title;
    QString seen_preview;
    bool seen_risky = false;
    callbacks.execute_powershell = [&executed](const sak::ai::AiCommandRequest&, const QString&) {
        executed = true;
        return successfulCommandResult();
    };
    callbacks.confirm = [&seen_title, &seen_preview, &seen_risky](const QString& title,
                                                                  const QString& preview,
                                                                  bool risky) {
        seen_title = title;
        seen_preview = preview;
        seen_risky = risky;
        return false;
    };
    const QJsonObject declined = sak::ai::AiWorkflowPowerShellToolRunner::run(
        QJsonObject{{QStringLiteral("command"), sensitive_command}},
        QStringLiteral("Install the app"),
        callbacks);
    QCOMPARE(declined.value(QStringLiteral("success")).toBool(true), false);
    QCOMPARE(declined.value(QStringLiteral("error_message")).toString(),
             QStringLiteral("User declined sensitive workflow command"));
    QCOMPARE(executed, false);
    QCOMPARE(seen_title, QStringLiteral("Sensitive Workflow Command"));
    QCOMPARE(seen_risky, true);
    QCOMPARE(seen_preview,
             QStringLiteral("Cached package installer execution requested after package-manager "
                            "handling. Continue only with explicit user approval and "
                            "verification evidence.\n\nInstall the app\n\nCommand: ") +
                 sensitive_command);

    // ...and approval lets it through, so the gate is a real decision, not a hard block.
    callbacks.confirm = [](const QString&, const QString&, bool) {
        return true;
    };
    const QJsonObject approved = sak::ai::AiWorkflowPowerShellToolRunner::run(
        QJsonObject{{QStringLiteral("command"), sensitive_command}}, {}, callbacks);
    QCOMPARE(approved.value(QStringLiteral("success")).toBool(false), true);
    QCOMPARE(executed, true);
}

void AiWorkflowPowerShellToolRunnerTests::successfulRunRecordsRedactedCommand() {
    QString recorded_preview;
    QJsonObject recorded_result;
    sak::ai::AiWorkflowPowerShellToolCallbacks callbacks;
    callbacks.allocate_command_id = [] {
        return QStringLiteral("cmd_success");
    };
    callbacks.execute_powershell = [](const sak::ai::AiCommandRequest& request, const QString&) {
        sak::ai::AiCommandResult result;
        result.started = true;
        result.exit_code = request.command.contains(QStringLiteral("Write-Output")) ? 0 : 1;
        result.stdout_text = QStringLiteral("ok");
        return result;
    };
    callbacks.record_command = [&recorded_preview, &recorded_result](const QString& preview,
                                                                     const QJsonObject& result) {
        recorded_preview = preview;
        recorded_result = result;
    };

    const QJsonObject result = sak::ai::AiWorkflowPowerShellToolRunner::run(
        QJsonObject{{QStringLiteral("command"), QStringLiteral("Write-Output token=secret-value")}},
        QStringLiteral("safe preview"),
        callbacks);

    QVERIFY(result.value(QStringLiteral("success")).toBool(false));
    QCOMPARE(result.value(QStringLiteral("command_id")).toString(), QStringLiteral("cmd_success"));
    QCOMPARE(result.value(QStringLiteral("command")).toString(),
             QStringLiteral("Write-Output token=[redacted]"));
    // What is recorded must be the SAME payload that is returned, not a reduced summary.
    QCOMPARE(recorded_result, result);
    QCOMPARE(result.value(QStringLiteral("stdout")).toString(), QStringLiteral("ok"));
    QCOMPARE(result.value(QStringLiteral("exit_code")).toInt(-1), 0);
    QCOMPARE(result.value(QStringLiteral("preview")).toString(), QStringLiteral("safe preview"));
    QCOMPARE(result.value(QStringLiteral("requires_admin")).toBool(true), false);

    // "success" is an AND over five result fields, not just `started`. A process that crashed
    // with a zero exit code (exit_status != 0) and one that timed out must both report false.
    callbacks.execute_powershell = [](const sak::ai::AiCommandRequest&, const QString&) {
        return crashedCommandResult();
    };
    const QJsonObject crashed = sak::ai::AiWorkflowPowerShellToolRunner::run(
        QJsonObject{{QStringLiteral("command"), QStringLiteral("Write-Output ok")}},
        QStringLiteral("safe preview"),
        callbacks);
    QCOMPARE(crashed.value(QStringLiteral("success")).toBool(true), false);

    callbacks.execute_powershell = [](const sak::ai::AiCommandRequest&, const QString&) {
        return timedOutCommandResult();
    };
    const QJsonObject timed_out = sak::ai::AiWorkflowPowerShellToolRunner::run(
        QJsonObject{{QStringLiteral("command"), QStringLiteral("Write-Output ok")}},
        QStringLiteral("safe preview"),
        callbacks);
    QCOMPARE(timed_out.value(QStringLiteral("success")).toBool(true), false);
}

void AiWorkflowPowerShellToolRunnerTests::clampsCallerControlledOutputCap() {
    int seen_cap = -1;
    sak::ai::AiCommandRequest seen_request;
    sak::ai::AiWorkflowPowerShellToolCallbacks callbacks;
    callbacks.allocate_command_id = [] {
        return QStringLiteral("cmd_cap");
    };
    callbacks.execute_powershell =
        [&seen_cap, &seen_request](const sak::ai::AiCommandRequest& request, const QString&) {
            seen_cap = request.max_output_bytes;
            seen_request = request;
            return successfulCommandResult();
        };

    const sak::ai::AiWorkflowPowerShellToolOptions options;

    // A near-INT_MAX request must be clamped down to the hard ceiling, not honored.
    const QJsonObject high = sak::ai::AiWorkflowPowerShellToolRunner::run(
        QJsonObject{{QStringLiteral("command"), QStringLiteral("Write-Output ok")},
                    {QStringLiteral("max_output_bytes"), 2'147'483'647}},
        {},
        callbacks);
    QVERIFY(high.value(QStringLiteral("success")).toBool(false));
    QCOMPARE(seen_cap, options.max_output_bytes);
    // THE CLAMPED VALUE MUST BE ONE THE BROKER ACCEPTS, which is the whole point of clamping
    // and is what this assertion used to miss. It pinned the literal 64 * 1024 * 1024 instead,
    // and that literal was FOUR TIMES what ExecutionBroker accepts: the runner reduced a large
    // request to 64 MiB, the broker refused it outright ("max_output_bytes 67108864 is outside
    // the range 1-16777216"), and the command never ran. The test asserted the drift.
    //
    // Asking the broker's own precondition function -- rather than naming a number here --
    // means a future widening of the runner's ceiling past the enforcer's turns this red,
    // whereas any assertion written as a literal would simply be updated to match.
    QVERIFY2(sak::ai::aiCommandPreconditionError(sak::ai::AiCommandTarget::PowerShell, seen_request)
                 .isEmpty(),
             qPrintable(sak::ai::aiCommandPreconditionError(sak::ai::AiCommandTarget::PowerShell,
                                                            seen_request)));
    // And pin the ceiling to the shared constant, so shrinking it silently still fails.
    QCOMPARE(options.max_output_bytes, sak::ai::kAiCommandOutputBytesCeiling);

    // A tiny request must be raised to the floor.
    const QJsonObject low = sak::ai::AiWorkflowPowerShellToolRunner::run(
        QJsonObject{{QStringLiteral("command"), QStringLiteral("Write-Output ok")},
                    {QStringLiteral("max_output_bytes"), 1}},
        {},
        callbacks);
    QVERIFY(low.value(QStringLiteral("success")).toBool(false));
    QCOMPARE(seen_cap, options.min_output_bytes);
    QCOMPARE(options.min_output_bytes, 1024);

    // Third arm of the same clamp: an ABSENT max_output_bytes must land on the default,
    // not on the floor or the ceiling.
    const QJsonObject omitted = sak::ai::AiWorkflowPowerShellToolRunner::run(
        QJsonObject{{QStringLiteral("command"), QStringLiteral("Write-Output ok")}}, {}, callbacks);
    QVERIFY(omitted.value(QStringLiteral("success")).toBool(false));
    QCOMPARE(seen_cap, options.default_output_bytes);
    QCOMPARE(options.default_output_bytes, 512 * 1024);
}

QTEST_GUILESS_MAIN(AiWorkflowPowerShellToolRunnerTests)
#include "test_ai_workflow_powershell_tool_runner.moc"
