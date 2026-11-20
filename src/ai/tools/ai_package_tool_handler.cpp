// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_package_tool_handler.h"

#include "sak/ai/ai_tool_error.h"
#include "sak/ai/tools/ai_tool_json.h"
#include "sak/offline_deployment_constants.h"

#include <QRegularExpression>
#include <QStringList>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kPackageToolName{"sak_package_manager"};
/// The longest package output a result carries.
constexpr int kPackageResultOutputMaxChars = 8000;
/// The longest search-result description a result carries.
constexpr int kPackageDescriptionMaxChars = 500;
/// The longest failed-search output a result carries in place of an error message.
constexpr int kPackageSearchErrorMaxChars = 1000;

}  // namespace

AiPackageToolHandler::AiPackageToolHandler(ChocolateyManager* chocolatey)
    : m_chocolatey(chocolatey) {}

QStringList AiPackageToolHandler::toolNames() const {
    return {QString(kPackageToolName)};
}

AiToolCallRequest AiPackageToolHandler::policyRequest(const QString& tool_name,
                                                      const QJsonObject& arguments) const {
    AiToolCallRequest request;
    request.tool_name = tool_name;
    request.operation = arguments.value(QStringLiteral("operation")).toString();
    request.command_preview = arguments.value(QStringLiteral("query")).toString();
    return request;
}

void AiPackageToolHandler::prepare(const QString& /*tool_name*/,
                                   const QJsonObject& arguments,
                                   const AiToolCallContext& /*context*/,
                                   AiToolPreparation* preparation) const {
    const AiPackageToolPlan plan = AiPackageToolPlanner::buildPlan(arguments);
    if (!plan.ok()) {
        preparation->refusal = plan.error_message;
        return;
    }
    if (plan.change_operation) {
        preparation->subject.kind = QStringLiteral("package");
        preparation->subject.target = plan.package_id;
        preparation->subject.command = changePreview(plan.operation, plan.package_id, plan.version);
    }
}

QJsonObject AiPackageToolHandler::execute(const QString& /*tool_name*/,
                                          const AiToolCallContext& context,
                                          const QJsonObject& arguments,
                                          const AiToolPolicyDecision& /*decision*/) const {
    // Judged and approved before the runner started it: nothing here asks.
    return run(context, arguments, {});
}

bool AiPackageToolHandler::available() const {
    return m_chocolatey != nullptr && m_chocolatey->isInitialized();
}

QJsonObject AiPackageToolHandler::run(const AiToolCallContext& context,
                                      const QJsonObject& arguments,
                                      const ChangeGate& gate) const {
    if (!aiAccessModeAllowsLocalExecution(context.access_mode)) {
        return toolError(QStringLiteral("Local package management is disabled in Chat mode"));
    }
    if (!available()) {
        return toolError(QStringLiteral("SAK bundled Chocolatey package manager is not available"));
    }
    const AiPackageToolPlan plan = AiPackageToolPlanner::buildPlan(arguments);
    if (!plan.ok()) {
        return toolError(plan.error_message);
    }
    QJsonObject query_result = queryOperation(context, arguments, plan);
    if (!query_result.isEmpty()) {
        return query_result;
    }
    return packageOperation(context, plan, gate);
}

QJsonObject AiPackageToolHandler::queryOperation(const AiToolCallContext& context,
                                                 const QJsonObject& arguments,
                                                 const AiPackageToolPlan& plan) const {
    if (plan.operation == QLatin1String("version")) {
        return versionResult();
    }
    if (plan.operation == QLatin1String("search")) {
        return searchResult(context, arguments, plan.query);
    }
    if (plan.operation == QLatin1String("outdated")) {
        context.reportNote(QStringLiteral("SAK package outdated check"));
        QJsonObject result;
        const QStringList outdated = m_chocolatey->getOutdatedPackages();
        result.insert(QStringLiteral("success"), true);
        result.insert(QStringLiteral("operation"), plan.operation);
        result.insert(QStringLiteral("packages"), QJsonArray::fromStringList(outdated));
        result.insert(QStringLiteral("package_count"), outdated.size());
        return result;
    }
    return {};
}

QJsonObject AiPackageToolHandler::packageOperation(const AiToolCallContext& context,
                                                   const AiPackageToolPlan& plan,
                                                   const ChangeGate& gate) const {
    QJsonObject preflight_result = preflight(context, plan);
    if (!preflight_result.isEmpty()) {
        return preflight_result;
    }
    const QString preview = changePreview(plan.operation, plan.package_id, plan.version);
    if (gate) {
        const QJsonObject refused = gate(context, preview);
        if (!refused.isEmpty()) {
            return refused;
        }
    }
    return executeChange(context, plan, preview);
}

QJsonObject AiPackageToolHandler::preflight(const AiToolCallContext& context,
                                            const AiPackageToolPlan& plan) const {
    if (plan.package_id.isEmpty()) {
        return toolError(QStringLiteral("%1 requires package_id").arg(plan.operation));
    }
    if (isReadOperation(plan.operation)) {
        return readResult(plan.operation, plan.package_id);
    }
    if (!isChangeOperation(plan.operation)) {
        return toolError(
            QStringLiteral("Unsupported package manager operation: %1").arg(plan.operation));
    }
    if (plan.operation == QLatin1String("install")) {
        const QString installed_version = m_chocolatey->getInstalledVersion(plan.package_id);
        const bool installed = !installed_version.isEmpty() ||
                               m_chocolatey->isPackageInstalled(plan.package_id);
        if (installed) {
            return alreadyInstalledResult(context, plan, installed_version);
        }
    }
    return {};
}

QJsonObject AiPackageToolHandler::executeChange(const AiToolCallContext& context,
                                                const AiPackageToolPlan& plan,
                                                const QString& preview) const {
    m_chocolatey->setDefaultTimeout(plan.timeout_seconds);
    context.reportNote(preview);
    context.reportOutput(QStringLiteral("[SAK Package Manager] %1").arg(preview));
    QJsonObject result = runChange(plan);
    if (plan.operation == QLatin1String("install")) {
        result.insert(QStringLiteral("preflight_checked"), true);
        result.insert(QStringLiteral("preflight_installed"), false);
    }
    return result;
}

QJsonObject AiPackageToolHandler::alreadyInstalledResult(const AiToolCallContext& context,
                                                         const AiPackageToolPlan& plan,
                                                         const QString& installed_version) const {
    QJsonObject result;
    result.insert(QStringLiteral("success"), true);
    result.insert(QStringLiteral("operation"), plan.operation);
    result.insert(QStringLiteral("package_id"), plan.package_id);
    result.insert(QStringLiteral("version"), plan.version);
    result.insert(QStringLiteral("installed"), true);
    result.insert(QStringLiteral("installed_version"), installed_version);
    result.insert(QStringLiteral("preflight_checked"), true);
    result.insert(QStringLiteral("preflight_installed"), true);
    result.insert(QStringLiteral("skipped"), true);
    result.insert(QStringLiteral("skip_reason"),
                  QStringLiteral("Package already installed; install not run"));
    result.insert(QStringLiteral("tool_path"), m_chocolatey->getChocoPath());
    context.reportNote(
        QStringLiteral("SAK package install skipped: %1 already installed").arg(plan.package_id));
    return result;
}

QJsonObject AiPackageToolHandler::versionResult() const {
    QJsonObject result;
    result.insert(QStringLiteral("success"), true);
    result.insert(QStringLiteral("operation"), QStringLiteral("version"));
    result.insert(QStringLiteral("chocolatey_version"), m_chocolatey->getChocoVersion());
    result.insert(QStringLiteral("tool_path"), m_chocolatey->getChocoPath());
    return result;
}

QJsonObject AiPackageToolHandler::searchResult(const AiToolCallContext& context,
                                               const QJsonObject& arguments,
                                               const QString& query) const {
    QStringList queries = jsonStringList(arguments.value(QStringLiteral("queries")));
    if (queries.isEmpty() && !query.isEmpty()) {
        queries << query;
    }
    queries.removeDuplicates();
    if (queries.isEmpty()) {
        return toolError(QStringLiteral("search requires query"));
    }

    QJsonArray all_packages;
    QJsonArray search_results;
    bool all_success = true;
    QStringList errors;
    for (const auto& package_query : queries) {
        context.reportNote(QStringLiteral("SAK package search: %1").arg(package_query));
        const auto search = m_chocolatey->searchPackage(package_query,
                                                        offline::kSearchResultsDefault);
        all_success = all_success && search.success;
        if (!search.success) {
            errors << (search.error_message.isEmpty()
                           ? search.output.left(kPackageSearchErrorMaxChars)
                           : search.error_message);
        }
        const auto packages = m_chocolatey->parseSearchResults(search.output);
        const QJsonArray package_json = packageInfoToJson(packages);
        for (const auto& item : package_json) {
            QJsonObject package = item.toObject();
            package.insert(QStringLiteral("source_query"), package_query);
            all_packages.append(package);
        }
        QJsonObject search_json;
        search_json.insert(QStringLiteral("query"), package_query);
        search_json.insert(QStringLiteral("success"), search.success);
        search_json.insert(QStringLiteral("exit_code"), search.exit_code);
        search_json.insert(QStringLiteral("error_message"), search.error_message);
        search_json.insert(QStringLiteral("package_count"), static_cast<int>(packages.size()));
        search_json.insert(QStringLiteral("packages"), package_json);
        search_results.append(search_json);
    }

    QJsonObject result;
    result.insert(QStringLiteral("success"), all_success && !queries.isEmpty());
    result.insert(QStringLiteral("operation"), QStringLiteral("search"));
    result.insert(QStringLiteral("query"), query);
    result.insert(QStringLiteral("queries"), stringListToJsonArray(queries));
    result.insert(QStringLiteral("search_results"), search_results);
    result.insert(QStringLiteral("packages"), all_packages);
    result.insert(QStringLiteral("package_count"), static_cast<int>(all_packages.size()));
    result.insert(QStringLiteral("error_message"), errors.join(QStringLiteral("; ")));
    return result;
}

QJsonObject AiPackageToolHandler::readResult(const QString& operation,
                                             const QString& package_id) const {
    QJsonObject result;
    result.insert(QStringLiteral("success"), true);
    result.insert(QStringLiteral("operation"), operation);
    result.insert(QStringLiteral("package_id"), package_id);
    if (operation == QLatin1String("is_installed")) {
        result.insert(QStringLiteral("installed"), m_chocolatey->isPackageInstalled(package_id));
        return result;
    }
    const QString installed_version = m_chocolatey->getInstalledVersion(package_id);
    result.insert(QStringLiteral("installed"), !installed_version.isEmpty());
    result.insert(QStringLiteral("installed_version"), installed_version);
    return result;
}

QString AiPackageToolHandler::changePreview(const QString& operation,
                                            const QString& package_id,
                                            const QString& version) {
    if (operation == QLatin1String("install")) {
        return QStringLiteral("Install Chocolatey package '%1'%2 using SAK package manager")
            .arg(package_id,
                 version.isEmpty() ? QString() : QStringLiteral(" version %1").arg(version));
    }
    if (operation == QLatin1String("uninstall")) {
        return QStringLiteral("Uninstall Chocolatey package '%1' using SAK package manager")
            .arg(package_id);
    }
    return QStringLiteral("Upgrade Chocolatey package '%1' using SAK package manager")
        .arg(package_id);
}

QJsonObject AiPackageToolHandler::runChange(const AiPackageToolPlan& plan) const {
    ChocolateyManager::Result package_result;
    if (plan.operation == QLatin1String("install")) {
        ChocolateyManager::InstallConfig config;
        config.package_name = plan.package_id;
        config.version = plan.version;
        config.version_locked = !plan.version.isEmpty();
        config.auto_confirm = true;
        config.timeout_seconds = plan.timeout_seconds;
        package_result = m_chocolatey->installPackage(config);
    } else if (plan.operation == QLatin1String("uninstall")) {
        package_result = m_chocolatey->uninstallPackage(plan.package_id, true);
    } else {
        package_result = m_chocolatey->upgradePackage(plan.package_id, true);
    }

    QJsonObject result;
    result.insert(QStringLiteral("operation"), plan.operation);
    result.insert(QStringLiteral("package_id"), plan.package_id);
    result.insert(QStringLiteral("version"), plan.version);
    result.insert(QStringLiteral("success"), package_result.success);
    result.insert(QStringLiteral("exit_code"), package_result.exit_code);
    result.insert(QStringLiteral("output"),
                  package_result.output.left(kPackageResultOutputMaxChars));
    result.insert(QStringLiteral("error_message"), package_result.error_message);
    result.insert(QStringLiteral("tool_path"), m_chocolatey->getChocoPath());
    return result;
}

bool AiPackageToolHandler::isReadOperation(const QString& operation) {
    return operation == QLatin1String("is_installed") ||
           operation == QLatin1String("installed_version");
}

bool AiPackageToolHandler::isChangeOperation(const QString& operation) {
    return operation == QLatin1String("install") || operation == QLatin1String("uninstall") ||
           operation == QLatin1String("upgrade");
}

QString AiPackageToolHandler::safePackageToken(const QString& value) {
    // Fail closed: returns the trimmed/lowercased token ONLY when every character is already in
    // the safe [a-z0-9_.+-] set; a token carrying any other character (e.g. the '/' in
    // 'fire/fox') is REJECTED (returns empty) rather than silently stripped into a DIFFERENT
    // valid package, which could redirect an install to the wrong product. No real package id
    // is anywhere near kMaxPackageIdChars long; an unbounded one is malformed input, so it is
    // rejected rather than carried into a command line.
    constexpr int kMaxPackageIdChars = 128;
    QString out = value.trimmed().toLower();
    static const QRegularExpression kValid(QStringLiteral(R"(^[a-z0-9_.+-]+$)"));
    if (out.isEmpty() || out.size() > kMaxPackageIdChars || !kValid.match(out).hasMatch()) {
        return {};
    }
    return out;
}

QJsonArray AiPackageToolHandler::packageInfoToJson(
    const std::vector<ChocolateyManager::PackageInfo>& packages) {
    QJsonArray array;
    for (const auto& package : packages) {
        QJsonObject item;
        item.insert(QStringLiteral("package_id"), package.package_id);
        item.insert(QStringLiteral("version"), package.version);
        item.insert(QStringLiteral("title"), package.title);
        item.insert(QStringLiteral("description"),
                    package.description.left(kPackageDescriptionMaxChars));
        item.insert(QStringLiteral("approved"), package.is_approved);
        item.insert(QStringLiteral("download_count"), package.download_count);
        array.append(item);
    }
    return array;
}

}  // namespace sak::ai
