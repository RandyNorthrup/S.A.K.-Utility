// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file install_script_parser.cpp
/// @brief Parser implementation for Chocolatey install scripts

#include "sak/install_script_parser.h"

#include "sak/logger.h"

#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <QTextStream>

#include <algorithm>
#include <optional>

namespace sak {

namespace {
constexpr auto kInstallPackagePattern =
    R"(Install-ChocolateyPackage\b([^;]*?)(?=\n\s*\n|\n[^\s-]|$))";
constexpr auto kInstallZipPackagePattern =
    R"(Install-ChocolateyZipPackage\b([^;]*?)(?=\n\s*\n|\n[^\s-]|$))";
constexpr auto kWebFilePattern = R"(Get-ChocolateyWebFile\b([^;]*?)(?=\n\s*\n|\n[^\s-]|$))";
constexpr auto kSplattingPattern = R"(\$(\w+)\s*=\s*@\{(.*?)\n\s*\})";
constexpr auto kVariableReferencePattern = R"(\$\{(\w+)\}|\$(\w+))";
constexpr auto kVariableAssignmentPattern = R"(\$%1\s*=\s*['\"]([^'\"]*?)['\"])";
constexpr auto kParameterPattern = R"(-%1\s+['\"']?([^'\"\s]+(?:\s[^'\"\s-]+)*)['\"']?)";
constexpr auto kQuotedParameterPattern = R"(-%1\s+['\"]([^'\"]*?)['\"])";
constexpr auto kQuotedHashtableValuePattern = R"(['\"]?%1['\"]?\s*=\s*['\"]([^'\"]*?)['\"])";
constexpr auto kUnquotedHashtableValuePattern = R"(['\"]?%1['\"]?\s*=\s*([^\s;,\n]+))";
constexpr int kVariableNameCaptureGroup = 1;
constexpr int kAlternateVariableNameCaptureGroup = 2;
constexpr qsizetype kOuterQuoteLength = 1;
constexpr qsizetype kOuterQuotePairLength = 2;

bool isReservedPowerShellVariable(const QString& variable_name) {
    static const QSet<QString> kReservedVariables = {
        "toolsDir",
        "toolsPath",
        "env",
        "PSScriptRoot",
        "true",
        "false",
        "null",
    };
    return kReservedVariables.contains(variable_name);
}

QString capturedVariableName(const QRegularExpressionMatch& match) {
    return match.captured(kVariableNameCaptureGroup).isEmpty()
               ? match.captured(kAlternateVariableNameCaptureGroup)
               : match.captured(kVariableNameCaptureGroup);
}

std::optional<QString> findVariableAssignment(const QString& variable_name, const QString& script) {
    // PowerShell variable names ignore case. adobereader assigns $MUIchecksum and passes
    // $MUIChecksum; read case-sensitively, the checksum stayed the text "$MUIChecksum", every
    // offline bundle refused the installer as altered, and the message blamed the vendor (review 3:
    // the installers' SHA-256 match the package's declared values).
    const QRegularExpression assign_pattern(QString::fromLatin1(kVariableAssignmentPattern)
                                                .arg(QRegularExpression::escape(variable_name)),
                                            QRegularExpression::CaseInsensitiveOption);
    const auto assign_match = assign_pattern.match(script);
    if (!assign_match.hasMatch()) {
        return std::nullopt;
    }
    return assign_match.captured(1);
}

QString stripOuterQuotes(QString value) {
    if ((value.startsWith('\'') && value.endsWith('\'')) ||
        (value.startsWith('"') && value.endsWith('"'))) {
        return value.mid(kOuterQuoteLength, value.length() - kOuterQuotePairLength);
    }
    return value;
}

}  // namespace

// ============================================================================
// Public API
// ============================================================================

ParsedInstallScript InstallScriptParser::parse(const QString& script_content) const {
    ParsedInstallScript result;
    result.original_script = script_content;

    if (script_content.trimmed().isEmpty()) {
        result.warnings.append("Empty script content");
        return result;
    }

    parseInstallChocolateyPackage(script_content, result);
    parseInstallChocolateyZipPackage(script_content, result);
    parseGetChocolateyWebFile(script_content, result);
    parseSplattingPattern(script_content, result);

    if (result.resources.isEmpty()) {
        result.warnings.append("No download URLs found in script");
    }

    sak::logInfo("[InstallScriptParser] Parsed script: {} resources, {} warnings",
                 static_cast<int>(result.resources.size()),
                 static_cast<int>(result.warnings.size()));

    return result;
}

ParsedInstallScript InstallScriptParser::parseFile(const QString& file_path) const {
    QFile file(file_path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        ParsedInstallScript result;
        result.warnings.append(QString("Cannot open file: %1").arg(file_path));
        sak::logWarning("[InstallScriptParser] Cannot open: {}", file_path.toStdString());
        return result;
    }

    QTextStream stream(&file);
    const QString content = stream.readAll();
    return parse(content);
}

// ============================================================================
// Install-ChocolateyPackage
// ============================================================================

void InstallScriptParser::extractInstallPackageParams(const QString& call_text,
                                                      const QString& script,
                                                      DownloadResource& resource,
                                                      ParsedInstallScript& result) const {
    resource.url = resolveVariables(extractParameter(call_text, "url"), script);

    QString url64 = extractParameter(call_text, "url64bit");
    if (url64.isEmpty()) {
        url64 = extractParameter(call_text, "url64");
    }
    resource.url_64bit = resolveVariables(url64, script);

    resource.checksum = resolveVariables(extractParameter(call_text, "checksum"), script);
    resource.checksum_type = resolveVariables(extractParameter(call_text, "checksumType"), script);
    resource.checksum_64bit = resolveVariables(extractParameter(call_text, "checksum64"), script);
    resource.checksum_type_64bit = resolveVariables(extractParameter(call_text, "checksumType64"),
                                                    script);
    resource.file_name = resolveVariables(extractParameter(call_text, "fileName"), script);

    const QString file_type = resolveVariables(extractParameter(call_text, "fileType"), script);
    if (!file_type.isEmpty()) {
        result.package_type = file_type;
    }

    const QString silent = extractParameter(call_text, "silentArgs");
    if (!silent.isEmpty()) {
        result.silent_args = resolveVariables(silent, script);
    }
}

void InstallScriptParser::parseInstallChocolateyPackage(const QString& script,
                                                        ParsedInstallScript& result) const {
    // Match: Install-ChocolateyPackage followed by parameters (possibly multiline)
    static const QRegularExpression kPattern(QString::fromLatin1(kInstallPackagePattern),
                                             QRegularExpression::CaseInsensitiveOption |
                                                 QRegularExpression::DotMatchesEverythingOption);

    auto matches = kPattern.globalMatch(script);
    while (matches.hasNext()) {
        const auto match = matches.next();
        const QString call_text = match.captured(1);
        const int pos = static_cast<int>(match.capturedStart());

        DownloadResource resource;
        resource.source_function = "Install-ChocolateyPackage";
        resource.line_number = lineNumberAt(script, pos);

        extractInstallPackageParams(call_text, script, resource, result);

        if (!resource.url.isEmpty() || !resource.url_64bit.isEmpty()) {
            result.resources.append(resource);
        }
    }
}

// ============================================================================
// Install-ChocolateyZipPackage
// ============================================================================

void InstallScriptParser::parseInstallChocolateyZipPackage(const QString& script,
                                                           ParsedInstallScript& result) const {
    static const QRegularExpression kPattern(QString::fromLatin1(kInstallZipPackagePattern),
                                             QRegularExpression::CaseInsensitiveOption |
                                                 QRegularExpression::DotMatchesEverythingOption);

    auto matches = kPattern.globalMatch(script);
    while (matches.hasNext()) {
        const auto match = matches.next();
        const QString call_text = match.captured(1);
        const int pos = static_cast<int>(match.capturedStart());

        DownloadResource resource;
        resource.source_function = "Install-ChocolateyZipPackage";
        resource.line_number = lineNumberAt(script, pos);
        resource.url = resolveVariables(extractParameter(call_text, "url"), script);
        resource.url_64bit = resolveVariables(extractParameter(call_text, "url64bit"), script);
        resource.checksum = resolveVariables(extractParameter(call_text, "checksum"), script);
        resource.checksum_type = resolveVariables(extractParameter(call_text, "checksumType"),
                                                  script);
        resource.checksum_64bit = resolveVariables(extractParameter(call_text, "checksum64"),
                                                   script);
        resource.checksum_type_64bit =
            resolveVariables(extractParameter(call_text, "checksumType64"), script);

        result.package_type = "zip";

        if (!resource.url.isEmpty() || !resource.url_64bit.isEmpty()) {
            result.resources.append(resource);
        }
    }
}

// ============================================================================
// Get-ChocolateyWebFile
// ============================================================================

void InstallScriptParser::parseGetChocolateyWebFile(const QString& script,
                                                    ParsedInstallScript& result) const {
    static const QRegularExpression kPattern(QString::fromLatin1(kWebFilePattern),
                                             QRegularExpression::CaseInsensitiveOption |
                                                 QRegularExpression::DotMatchesEverythingOption);

    auto matches = kPattern.globalMatch(script);
    while (matches.hasNext()) {
        const auto match = matches.next();
        const QString call_text = match.captured(1);
        const int pos = static_cast<int>(match.capturedStart());

        DownloadResource resource;
        resource.source_function = "Get-ChocolateyWebFile";
        resource.line_number = lineNumberAt(script, pos);
        resource.url = resolveVariables(extractParameter(call_text, "url"), script);
        resource.url_64bit = resolveVariables(extractParameter(call_text, "url64bit"), script);
        resource.file_name = resolveVariables(extractParameter(call_text, "fileName"), script);
        resource.checksum = resolveVariables(extractParameter(call_text, "checksum"), script);
        resource.checksum_type = resolveVariables(extractParameter(call_text, "checksumType"),
                                                  script);
        resource.checksum_64bit = resolveVariables(extractParameter(call_text, "checksum64"),
                                                   script);
        resource.checksum_type_64bit =
            resolveVariables(extractParameter(call_text, "checksumType64"), script);

        if (!resource.url.isEmpty() || !resource.url_64bit.isEmpty()) {
            result.resources.append(resource);
        }
    }
}

// ============================================================================
// Splatting Pattern (@packageArgs)
// ============================================================================

void InstallScriptParser::parseSplattingPattern(const QString& script,
                                                ParsedInstallScript& result) const {
    // Match: $anyVariable = @{ ... } where closing } is on its own line.
    // Using \n\s*\} avoids stopping at } inside ${varName} mid-line.
    static const QRegularExpression kPattern(QString::fromLatin1(kSplattingPattern),
                                             QRegularExpression::CaseInsensitiveOption |
                                                 QRegularExpression::DotMatchesEverythingOption);

    auto matches = kPattern.globalMatch(script);
    while (matches.hasNext()) {
        const auto match = matches.next();
        appendUniqueSplattingResource(result, buildSplattingResource(script, match, result));
    }
}

DownloadResource InstallScriptParser::buildSplattingResource(const QString& script,
                                                             const QRegularExpressionMatch& match,
                                                             ParsedInstallScript& result) const {
    const QString block = match.captured(2);

    DownloadResource resource;
    resource.source_function = QString("splatting (@%1)").arg(match.captured(1));
    resource.line_number = lineNumberAt(script, static_cast<int>(match.capturedStart()));
    resource.url = resolveVariables(extractHashtableValue(block, "url"), script);

    QString url64 = extractHashtableValue(block, "url64bit");
    if (url64.isEmpty()) {
        url64 = extractHashtableValue(block, "url64");
    }
    resource.url_64bit = resolveVariables(url64, script);
    resource.checksum = resolveVariables(extractHashtableValue(block, "checksum"), script);
    resource.checksum_type = resolveVariables(extractHashtableValue(block, "checksumType"), script);
    resource.checksum_64bit = resolveVariables(extractHashtableValue(block, "checksum64"), script);
    resource.checksum_type_64bit = resolveVariables(extractHashtableValue(block, "checksumType64"),
                                                    script);
    resource.file_name = resolveVariables(extractHashtableValue(block, "fileName"), script);

    const QString file_type = extractHashtableValue(block, "fileType");
    if (!file_type.isEmpty()) {
        result.package_type = resolveVariables(file_type, script);
    }

    const QString silent = extractHashtableValue(block, "silentArgs");
    if (!silent.isEmpty()) {
        result.silent_args = resolveVariables(silent, script);
    }

    return resource;
}

void InstallScriptParser::appendUniqueSplattingResource(ParsedInstallScript& result,
                                                        const DownloadResource& resource) {
    if (resource.url.isEmpty() && resource.url_64bit.isEmpty()) {
        return;
    }

    const auto duplicate = std::ranges::any_of(result.resources,

                                               [&resource](const DownloadResource& existing) {
                                                   return existing.url == resource.url &&
                                                          existing.url_64bit == resource.url_64bit;
                                               });
    if (!duplicate) {
        result.resources.append(resource);
        result.uses_splatting = true;
    }
}

// ============================================================================
// Variable Resolution
// ============================================================================

QString InstallScriptParser::resolveVariables(const QString& value, const QString& script) {
    if (value.isEmpty()) {
        return value;
    }

    // Match $variableName or ${variableName} references
    static const QRegularExpression kVarPattern(QString::fromLatin1(kVariableReferencePattern));

    QString resolved = value;
    int iterations = 0;
    constexpr int kMaxResolutionDepth = 5;

    while (resolved.contains('$') && iterations < kMaxResolutionDepth) {
        const auto match = kVarPattern.match(resolved);
        if (!match.hasMatch()) {
            break;
        }

        const QString var_name = capturedVariableName(match);
        if (isReservedPowerShellVariable(var_name)) {
            break;
        }

        const std::optional<QString> assigned_value = findVariableAssignment(var_name, script);
        if (!assigned_value.has_value()) {
            break;
        }

        // Substitute ONLY the matched span, and fail closed if the result would exceed a sane
        // bound. QString::replace(QString, QString) replaces EVERY occurrence, so an assignment
        // whose value itself references the same/another chained variable multiplies the token
        // count each pass -- a billion-laughs expansion (K^depth) from a tiny attacker-authored
        // chocolateyInstall.ps1. Replacing just the matched span removes that multiplication and
        // also fixes replace-all corrupting a reference that is a prefix of a longer name (e.g. $b
        // inside $bc). An empty return makes the downstream url/checksum gate refuse.
        constexpr qsizetype kMaxResolvedLength = 8LL * 1024;
        if (resolved.size() - match.capturedLength() + assigned_value->size() >
            kMaxResolvedLength) {
            return {};
        }
        resolved.replace(match.capturedStart(), match.capturedLength(), *assigned_value);
        iterations++;
    }

    return stripOuterQuotes(resolved);
}

// ============================================================================
// Parameter Extraction
// ============================================================================

QString InstallScriptParser::extractParameter(const QString& call_text, const QString& param_name) {
    // Match: -paramName 'value' or -paramName "value" or -paramName $var
    const QRegularExpression pattern(
        QString::fromLatin1(kParameterPattern).arg(QRegularExpression::escape(param_name)),
        QRegularExpression::CaseInsensitiveOption);

    const auto match = pattern.match(call_text);
    if (!match.hasMatch()) {
        return {};
    }

    QString value = match.captured(1).trimmed();

    // Handle quoted strings: -param 'some value'
    const QRegularExpression quoted_pattern(
        QString::fromLatin1(kQuotedParameterPattern).arg(QRegularExpression::escape(param_name)),
        QRegularExpression::CaseInsensitiveOption);

    const auto quoted_match = quoted_pattern.match(call_text);
    if (quoted_match.hasMatch()) {
        return quoted_match.captured(1).trimmed();
    }

    return value;
}

QString InstallScriptParser::extractHashtableValue(const QString& block, const QString& key) {
    // Quoted values first -- handles URLs containing ${var} or special chars
    const QRegularExpression quoted_pattern(
        QString::fromLatin1(kQuotedHashtableValuePattern).arg(QRegularExpression::escape(key)),
        QRegularExpression::CaseInsensitiveOption);

    auto match = quoted_pattern.match(block);
    if (match.hasMatch()) {
        return match.captured(1).trimmed();
    }

    // Fallback: unquoted values (variable references like $varName)
    const QRegularExpression unquoted_pattern(
        QString::fromLatin1(kUnquotedHashtableValuePattern).arg(QRegularExpression::escape(key)),
        QRegularExpression::CaseInsensitiveOption);

    match = unquoted_pattern.match(block);
    if (match.hasMatch()) {
        return match.captured(1).trimmed();
    }

    return {};
}

int InstallScriptParser::lineNumberAt(const QString& script, int position) {
    if (position < 0 || position > script.length()) {
        return 0;
    }
    return static_cast<int>(script.left(position).count('\n')) + 1;
}

}  // namespace sak
