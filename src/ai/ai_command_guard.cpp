// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_command_guard.h"

#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <utility>

namespace sak::ai {

namespace {

/// The guard's patterns, compiled together the first time a command is judged.
///
/// Every literal double quote is spelled \x22, the same character to the regex engine. A quote
/// inside a raw string makes lizard's C++ tokenizer lose its place, after which it measures none of
/// the functions that follow: the complexity gate then passes code it never saw.
struct GuardPatterns {
    QRegularExpression read_command{QStringLiteral(
                                        R"((?:^|[\s{}()])(?:get-content|gc|cat|type)(?=$|\s))"),
                                    QRegularExpression::CaseInsensitiveOption};
    QRegularExpression quoted_text{
        QStringLiteral(R"regex('(?:''|[^'])*(?:'|$)|\x22(?:`.|\x22\x22|[^\x22])*(?:\x22|$))regex")};
    QRegularExpression quoted_call_read{
        QStringLiteral(R"(^\s*&\s*(['\x22])(?:get-content|gc|cat|type)\1(?=$|\s))"),
        QRegularExpression::CaseInsensitiveOption};
    QRegularExpression interpolated_read{
        QStringLiteral(
            R"regex(\x22(?:(?:`.)|[^\x22`])*(?<!`)\$\([^)]*\b(?:get-content|gc|cat|type)\b[^)]*\)(?:(?:`.)|[^\x22`])*\x22)regex"),
        QRegularExpression::CaseInsensitiveOption};
    QRegularExpression binary_extension{
        QStringLiteral(
            R"(\.(?:exe|dll|bin|db|db3|sqlite|sdb|zip|7z|msi|cab|sys|png|jpe?g|gif|webp|pdf)(?:['\x22`\s;)]|$))"),
        QRegularExpression::CaseInsensitiveOption};
    // The HKLM/HKCU hive root or its SOFTWARE key, as a recursion target. Every spelling PowerShell
    // accepts for those is covered: the drive form with or without its backslash (`HKLM:\`,
    // `HKLM:`, `HKLM:Software`), the provider form long or short (`Registry::HKEY_LOCAL_MACHINE`,
    // `Registry::HKLM\Software`), and a trailing `\` or `\*` wildcard. Only `HKLM:\Software` and
    // the long provider form used to match, so `HKLM:\Software\*`, a bare hive root and the short
    // provider form recursed the whole hive unchecked. A runaway-output guardrail, not a boundary.
    QRegularExpression registry_root{
        QStringLiteral(
            R"((?:(?:hklm|hkcu):\\?|registry::(?:hkey_(?:local_machine|)"
            R"(current_user)|hklm|hkcu)\\?)(?:software)?(?:\\?\*|\\)?(?:['\x22`\s,;)]|$))"),
        QRegularExpression::CaseInsensitiveOption};
    QRegularExpression active_recurse{QStringLiteral("(?:^|\\s)-rec(?:u(?:r(?:s(?:e)?)?)?)?"
                                                     "(?:\\s*:\\s*\\$true)?(?:$|[\\s,)])"),
                                      QRegularExpression::CaseInsensitiveOption};
    QRegularExpression pid_assignment{QStringLiteral(
                                          R"((^|[;\s])(?:\[[^\]]+\])?\$pid\s*=|\[ref\]\s*\$pid\b)"),
                                      QRegularExpression::CaseInsensitiveOption};
    QRegularExpression bypass_switch{QStringLiteral(
                                         R"((?:^|[\s;|&'\x22`(])[-/]{1,2}(?:ignore-?checksums?)"
                                         R"(|allow-?empty-?checksums?|skip-?checksums?)"
                                         R"(|download-?checksums?(?:-?x64)?|checksums?(?:64)?)"
                                         R"(|checksum-?type)\b)"),
                                     QRegularExpression::CaseInsensitiveOption};
    // TEMP and TMP: both name the temp folder and Chocolatey's cache lives under either, so knowing
    // only `temp` let `& "$env:TMP\chocolatey\pkg\1.0\setup.exe"` run a cached installer unasked.
    QRegularExpression chocolatey_temp_environment{
        QStringLiteral(R"((?:\$env:te?mp|\$\{env:te?mp\}|%te?mp%)[\\/]chocolatey[\\/])"),
        QRegularExpression::CaseInsensitiveOption};
    // `choco feature disable --name=checksumFiles` turns checksum verification off for EVERY later
    // install -- a bypass as complete as --ignore-checksums, and one that outlives the command. The
    // switch rule needs a '-' or '/' directly before "checksum", which the feature NAME never has.
    // Order-independent, since an option may precede the subcommand. Re-ENABLING the feature is
    // allowed; enabling allowEmptyChecksums is caught by the substring list below.
    QRegularExpression checksum_feature_disable{
        QStringLiteral(R"(\bfeature\b(?=.*\bdisable\b)(?=.*\bchecksumfiles\b))"),
        QRegularExpression::CaseInsensitiveOption};
    QRegularExpression chocolatey_install_cache{
        QStringLiteral(R"((?:\$env:chocolateyinstall|\$\{env:chocolateyinstall\}|)"
                       R"(%chocolateyinstall%)[\\/](?:lib-bad|cache|temp)[\\/])"),
        QRegularExpression::CaseInsensitiveOption};
    QRegularExpression chocolatey_temp_path{QStringLiteral(
                                                R"([\\/](?:data[\\/])?temp[\\/]chocolatey[\\/])"),
                                            QRegularExpression::CaseInsensitiveOption};
    QRegularExpression chocolatey_root_cache{
        QStringLiteral(R"([\\/]chocolatey[\\/](?:lib-bad|cache|temp)[\\/])"),
        QRegularExpression::CaseInsensitiveOption};
    QRegularExpression installer_extension{
        QStringLiteral(R"(\.(?:exe|msi|msix|msixbundle|appx)(?:['\x22`\s;)]|$))"),
        QRegularExpression::CaseInsensitiveOption};
};

const GuardPatterns& patterns() {
    static const GuardPatterns kPatterns;
    return kPatterns;
}

bool isClauseSeparator(QChar ch) {
    return ch == QLatin1Char(';') || ch == QLatin1Char('|') || ch == QLatin1Char('&') ||
           ch == QLatin1Char('\n') || ch == QLatin1Char('\r');
}

bool beginsCallOperatorClause(const QString& current) {
    const QString trimmed = current.trimmed();
    return trimmed.isEmpty() || QStringLiteral("({=,:").contains(trimmed.back());
}

struct ClauseScanState {
    QChar quote;
    bool escaped{false};
};

void appendCompletedClause(QStringList* clauses, QString* current) {
    const QString clause = current->trimmed();
    if (!clause.isEmpty()) {
        clauses->append(clause);
    }
    current->clear();
}

bool consumeEscapedClauseCharacter(QChar ch, ClauseScanState* state, QString* current) {
    if (state->escaped) {
        current->append(ch);
        state->escaped = false;
        return true;
    }
    if (state->quote != QLatin1Char('\'') && (ch == QLatin1Char('`') || ch == QLatin1Char('^'))) {
        current->append(ch);
        state->escaped = true;
        return true;
    }
    return false;
}

bool consumeClauseQuote(const QString& command,
                        qsizetype* index,
                        ClauseScanState* state,
                        QString* current) {
    const QChar ch = command.at(*index);
    if (ch != QLatin1Char('\'') && ch != QLatin1Char('"')) {
        return false;
    }
    if (state->quote.isNull()) {
        state->quote = ch;
    } else if (state->quote == ch) {
        if (*index + 1 < command.size() && command.at(*index + 1) == ch) {
            current->append(ch);
            ++(*index);
        } else {
            state->quote = QChar();
        }
    }
    current->append(ch);
    return true;
}

QStringList splitCommandClauses(const QString& normalized_command) {
    QStringList clauses;
    QString current;
    ClauseScanState state;
    for (qsizetype index = 0; index < normalized_command.size(); ++index) {
        const QChar ch = normalized_command.at(index);
        if (consumeEscapedClauseCharacter(ch, &state, &current)) {
            continue;
        }
        if (consumeClauseQuote(normalized_command, &index, &state, &current)) {
            continue;
        }
        if (state.quote.isNull() && isClauseSeparator(ch)) {
            if (ch == QLatin1Char('&') && beginsCallOperatorClause(current)) {
                appendCompletedClause(&clauses, &current);
                current.append(ch);
                continue;
            }
            appendCompletedClause(&clauses, &current);
            continue;
        }
        current.append(ch);
    }
    appendCompletedClause(&clauses, &current);
    return clauses;
}

QStringList commandSecurityClauses(const AiCommandRequest& request) {
    const QString normalized_command = request.command.toLower();
    QStringList clauses = splitCommandClauses(normalized_command);
    const QString direct_process = QStringLiteral("%1 %2")
                                       .arg(request.program,
                                            request.arguments.join(QLatin1Char(' ')))
                                       .trimmed();
    if (!direct_process.isEmpty()) {
        clauses.append(direct_process.toLower());
    }
    return clauses;
}

bool commandContainsBinaryContentRead(const QStringList& clauses) {
    return std::any_of(clauses.cbegin(), clauses.cend(), [](const QString& clause) {
        QString command_syntax = clause;
        command_syntax.replace(patterns().quoted_text, QStringLiteral(" "));
        const bool reads_content = patterns().read_command.match(command_syntax).hasMatch() ||
                                   patterns().quoted_call_read.match(clause).hasMatch() ||
                                   patterns().interpolated_read.match(clause).hasMatch();
        return reads_content && patterns().binary_extension.match(clause).hasMatch();
    });
}

bool commandContainsBroadRegistryRecursion(const QStringList& clauses) {
    return std::any_of(clauses.cbegin(), clauses.cend(), [](const QString& clause) {
        return patterns().registry_root.match(clause).hasMatch() &&
               patterns().active_recurse.match(clause).hasMatch();
    });
}

bool commandContainsPowerShellPidMutation(const QStringList& clauses) {
    return std::any_of(clauses.cbegin(), clauses.cend(), [](const QString& clause) {
        return patterns().pid_assignment.match(clause).hasMatch();
    });
}

bool commandContainsChecksumBypass(const QStringList& clauses) {
    // The hyphen is OPTIONAL between every word, and the trailing 's' is optional too. The
    // previous version listed fixed spellings and claimed "the singular spellings also catch the
    // plural switches" -- but that only held for the UNHYPHENATED singular. `--ignore-checksum`,
    // the hyphenated singular, matched none of them and passed the guard unblocked, while
    // Chocolatey accepts it perfectly well.
    //
    // CHECKSUM SUBSTITUTION is included, because the refusal message has always claimed to stop
    // it ("Do not pass --ignore-checksums, substitute checksums, ...") while nothing checked for
    // it. Supplying --checksum/--download-checksum means the download is verified against a value
    // the CALLER chose, which defeats verification exactly as thoroughly as skipping it.
    //
    // A switch prefix is required (- / -- / /), so ordinary prose that merely contains the word
    // "checksum" in a preview or a comment does not trip the guard.
    return std::any_of(clauses.cbegin(), clauses.cend(), [](const QString& clause) {
        return patterns().bypass_switch.match(clause).hasMatch() ||
               patterns().checksum_feature_disable.match(clause).hasMatch() ||
               clause.contains(QStringLiteral("chocolateyignorechecksums")) ||
               clause.contains(QStringLiteral("chocolateyallowemptychecksums")) ||
               clause.contains(QStringLiteral("ignorechecksum")) ||
               clause.contains(QStringLiteral("allowemptychecksum")) ||
               clause.contains(QStringLiteral("skipchecksum"));
    });
}

bool clauseContainsChocolateyCachePath(const QString& clause) {
    return patterns().chocolatey_temp_environment.match(clause).hasMatch() ||
           patterns().chocolatey_install_cache.match(clause).hasMatch() ||
           patterns().chocolatey_temp_path.match(clause).hasMatch() ||
           patterns().chocolatey_root_cache.match(clause).hasMatch();
}

bool commandContainsCachedPackageInstallerRun(const QStringList& clauses) {
    // Any reference to a package-cache installer needs approval. Requiring one of a fixed
    // set of launch verbs failed open: request.program can name the installer directly,
    // and "msiexec /i", &"path" without a space, a tab-separated call operator or an
    // environment-variable path all launch it without matching any of those verbs.
    return std::any_of(clauses.cbegin(), clauses.cend(), [](const QString& clause) {
        return clauseContainsChocolateyCachePath(clause) &&
               patterns().installer_extension.match(clause).hasMatch();
    });
}

QString commandGuardBlockError(const QStringList& clauses) {
    if (commandContainsBinaryContentRead(clauses)) {
        return QStringLiteral(
            "Blocked binary file dump. Use Get-Item, Get-FileHash, Authenticode signature checks, "
            "or Format-Hex -Count for a small sample instead of Get-Content/cat/type.");
    }
    if (commandContainsBroadRegistryRecursion(clauses)) {
        return QStringLiteral(
            "Blocked broad recursive registry scan. Query exact uninstall/vendor keys instead and "
            "cap output with Select-Object -First.");
    }
    if (commandContainsPowerShellPidMutation(clauses)) {
        return QStringLiteral(
            "Blocked PowerShell $PID mutation. $PID is a read-only automatic variable; use a "
            "different variable such as $processId or $windowProcessId.");
    }
    if (commandContainsChecksumBypass(clauses)) {
        return QStringLiteral(
            "Blocked package checksum bypass. Do not pass --ignore-checksums, substitute "
            "checksums, or run cached installers after a package checksum mismatch.");
    }
    return {};
}

QString commandGuardApprovalReason(const QStringList& clauses) {
    if (commandContainsCachedPackageInstallerRun(clauses)) {
        return QStringLiteral(
            "Cached package installer execution requested after package-manager handling. "
            "Continue only with explicit user approval and verification evidence.");
    }
    return {};
}

}  // namespace

AiCommandGuardResult::AiCommandGuardResult(QString block_error, QString approval_reason)
    : m_block_error(std::move(block_error)), m_approval_reason(std::move(approval_reason)) {}

AiCommandGuardResult evaluateCommandGuard(const AiCommandRequest& request) {
    const QStringList clauses = commandSecurityClauses(request);
    QString block_error = commandGuardBlockError(clauses);
    if (!block_error.isEmpty()) {
        return {std::move(block_error), {}};
    }
    return {{}, commandGuardApprovalReason(clauses)};
}

}  // namespace sak::ai
