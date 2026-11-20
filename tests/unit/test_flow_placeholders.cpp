// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The ${key} placeholder grammar of a workflow step (flow_placeholders.h): a value filled into a
// PowerShell single-quoted literal has its quotes doubled, and a shell command template is
// accepted only when every placeholder in it is provably inert (inside a '...' literal for
// PowerShell, none at all for cmd.exe). Moved here with the code from the old AI workflow tests.

#include "sak/flow/flow_placeholders.h"

#include <QTest>

using namespace sak::flow;

class FlowPlaceholdersTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void singleQuotedModeEscapesEmbeddedQuotes();
    void templateSingleQuoteSafetyGatesRawPlaceholders();
    void templateSingleQuoteScannerLexesQuotingContext();
    void cmdTemplateRejectsEveryPlaceholder();
};

void FlowPlaceholdersTests::singleQuotedModeEscapesEmbeddedQuotes() {
    // B12-03 / B1-05: a placeholder value substituted into a PowerShell single-quoted literal
    // must have its single quotes doubled, so a malicious value cannot break out of the quotes
    // and inject a command. Raw mode (used only for non-shell contexts like prompts) must not
    // escape, proving the escaping is a deliberate, mode-gated behavior.
    FlowPlaceholderContext context;
    context.user_message = QStringLiteral("x'; Remove-Item C:\\ -Recurse; '");
    const QString tmpl = QStringLiteral("Write-Output '${user_message}'");

    const QString quoted =
        substituteFlowPlaceholders(tmpl, context, FlowPlaceholderMode::PowerShellSingleQuoted);
    // Every embedded single quote is doubled; the injected value stays inside one literal.
    QCOMPARE(quoted, QStringLiteral("Write-Output 'x''; Remove-Item C:\\ -Recurse; '''"));

    const QString raw = substituteFlowPlaceholders(tmpl, context, FlowPlaceholderMode::Raw);
    // Raw mode leaves the single quotes intact (never used to build a shell command).
    QCOMPARE(raw, QStringLiteral("Write-Output 'x'; Remove-Item C:\\ -Recurse; ''"));
    QVERIFY(quoted != raw);
}

void FlowPlaceholdersTests::templateSingleQuoteSafetyGatesRawPlaceholders() {
    // CODEX_REVIEW_4 M-B1-21: the single-quote escaping is only sufficient when every ${...}
    // placeholder sits INSIDE a single-quoted literal. Validate that invariant at load.
    // Safe: placeholder inside '...', including the $var='${...}' capture the bundled templates
    // use.
    QVERIFY(powerShellCommandTemplateIsSingleQuoteSafe(
        QStringLiteral("Write-Output '${user_message}'")));
    QVERIFY(powerShellCommandTemplateIsSingleQuoteSafe(QStringLiteral("$name='${app_name}'; foo")));
    // '' escaped quotes inside a literal keep the span open, so a following placeholder is safe.
    QVERIFY(powerShellCommandTemplateIsSingleQuoteSafe(QStringLiteral("$x='a''b ${app_name}'")));
    // No placeholders at all -> safe (PowerShell $vars/${braced:with:colon} are not our grammar).
    QVERIFY(
        powerShellCommandTemplateIsSingleQuoteSafe(QStringLiteral("Write-Output $LASTEXITCODE")));

    // Unsafe: placeholder OUTSIDE any single-quoted literal -> raw injection risk, rejected.
    QString error;
    QVERIFY(!powerShellCommandTemplateIsSingleQuoteSafe(
        QStringLiteral("Write-Output ${user_message}"), &error));
    QCOMPARE(error,
             QStringLiteral("PowerShell workflow command places placeholder '${user_message}' "
                            "outside a single-quoted literal, so its value would be injected "
                            "unescaped"));
    // Unsafe: placeholder after the single-quoted span has closed.
    QVERIFY(!powerShellCommandTemplateIsSingleQuoteSafe(
        QStringLiteral("$a='x'; Invoke-Expression ${user_message}")));
}

void FlowPlaceholdersTests::templateSingleQuoteScannerLexesQuotingContext() {
    // R5 p1_ai-3: the placement check used to toggle on EVERY single quote, so an
    // apostrophe that is not a delimiter (one inside a double-quoted string, a comment or a
    // here-string) flipped the scanner's idea of the quoting context and a bare placeholder
    // passed. The scanner now lexes the constructs it accepts and refuses the rest.
    // The bypass: the ' inside "'" is string CONTENT, so ${user_message} really is bare code.
    QString error;
    QVERIFY(!powerShellCommandTemplateIsSingleQuoteSafe(QStringLiteral("$x=\"'\"; ${user_message}"),
                                                        &error));
    QCOMPARE(error,
             QStringLiteral("PowerShell workflow command places placeholder '${user_message}' "
                            "outside a single-quoted literal, so its value would be injected "
                            "unescaped"));
    // Same shape with the quote-carrying string reached through an escaped quote.
    QVERIFY(!powerShellCommandTemplateIsSingleQuoteSafe(
        QStringLiteral("Write-Output \"it`'s\"; ${user_message}")));
    // A double-quoted string that legitimately closes leaves the scanner in command
    // position, so a following bare placeholder is still rejected.
    QVERIFY(!powerShellCommandTemplateIsSingleQuoteSafe(
        QStringLiteral("Write-Output \"a\"; ${app_name}")));

    // A double-quoted string BEFORE the placeholder is lexed exactly, so the bundled
    // "quote the value, then use it in a -like filter" shape keeps working.
    QVERIFY(powerShellCommandTemplateIsSingleQuoteSafe(
        QStringLiteral("Write-Output \"scan\"; $name='${app_name}'; Get-Item")));
    // A backtick escapes the next character, so an escaped quote never opens a literal.
    QVERIFY(!powerShellCommandTemplateIsSingleQuoteSafe(
        QStringLiteral("Write-Output `'; ${user_message}")));
    // A backtick immediately before the placeholder escapes its '$': the value would be
    // spliced into command position, so it must not be accepted as "inside a literal".
    QVERIFY(!powerShellCommandTemplateIsSingleQuoteSafe(QStringLiteral("Write-Output `${x}")));

    // Constructs the scanner does not lex are refused rather than guessed at (fail closed).
    QString construct_error;
    QVERIFY(!powerShellCommandTemplateIsSingleQuoteSafe(
        QStringLiteral("# it's fine\n$name='${app_name}'"), &construct_error));
    QCOMPARE(construct_error,
             QStringLiteral("PowerShell workflow command uses a comment before placeholder "
                            "'${app_name}', so the placeholder's quoting context cannot be "
                            "proven"));
    QString block_comment_error;
    QVERIFY(!powerShellCommandTemplateIsSingleQuoteSafe(
        QStringLiteral("<# it's fine #>$name='${app_name}'"), &block_comment_error));
    QCOMPARE(block_comment_error,
             QStringLiteral("PowerShell workflow command uses a comment before placeholder "
                            "'${app_name}', so the placeholder's quoting context cannot be "
                            "proven"));
    QString here_string_error;
    QVERIFY(!powerShellCommandTemplateIsSingleQuoteSafe(
        QStringLiteral("$t=@'\nit's\n'@; $name='${app_name}'"), &here_string_error));
    QCOMPARE(here_string_error,
             QStringLiteral("PowerShell workflow command uses a here-string before placeholder "
                            "'${app_name}', so the placeholder's quoting context cannot be "
                            "proven"));
    QString subexpression_error;
    QVERIFY(!powerShellCommandTemplateIsSingleQuoteSafe(
        QStringLiteral("Write-Output \"$(Get-Date -Format \"'\")\"; $n='${app_name}'"),
        &subexpression_error));
    QCOMPARE(subexpression_error,
             QStringLiteral("PowerShell workflow command uses a $( ) subexpression inside a "
                            "double-quoted string before placeholder '${app_name}', so the "
                            "placeholder's quoting context cannot be proven"));
}

void FlowPlaceholdersTests::cmdTemplateRejectsEveryPlaceholder() {
    // R5 p1_ai-2: run_cmd commands were substituted in Raw mode with no placement check and
    // no escaping. cmd.exe has no literal-quoting construct that makes an arbitrary value
    // inert, so a placeholder is rejected outright instead of escaped-and-hoped.
    QVERIFY(cmdCommandTemplateIsPlaceholderFree(QStringLiteral("ipconfig /all")));
    QVERIFY(cmdCommandTemplateIsPlaceholderFree(QString()));
    // %VAR% is cmd.exe's own expansion, not the workflow placeholder grammar.
    QVERIFY(cmdCommandTemplateIsPlaceholderFree(QStringLiteral("echo %PATH%")));

    QString error;
    QVERIFY(!cmdCommandTemplateIsPlaceholderFree(QStringLiteral("echo ${user_message}"), &error));
    QVERIFY(error.contains(QStringLiteral("${user_message}")));
    // Quoting the placeholder does NOT make it safe in cmd.exe, so it is rejected too.
    QVERIFY(!cmdCommandTemplateIsPlaceholderFree(QStringLiteral("findstr \"${app_name}\" a.txt")));
    QVERIFY(!cmdCommandTemplateIsPlaceholderFree(QStringLiteral("dir ${result_scan_path}")));
}

QTEST_GUILESS_MAIN(FlowPlaceholdersTests)
#include "test_flow_placeholders.moc"
