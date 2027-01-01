// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_session_search_tool_handler.h"

#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_tool_error.h"

#include <QJsonArray>

#include <algorithm>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kSessionSearchToolName{"sak_session_search"};

QString queryOf(const QJsonObject& arguments) {
    return arguments.value(QStringLiteral("query")).toString().trimmed();
}

QJsonObject storeUnavailableResult() {
    QJsonObject result = toolError(QStringLiteral("AI session store is not available"));
    result.insert(QStringLiteral("failure_class"), QStringLiteral("session_store_unavailable"));
    return result;
}

QJsonObject hitJson(const AiSessionSearchResult& hit) {
    QJsonObject item;
    item.insert(QStringLiteral("session_id"), hit.session.id);
    item.insert(QStringLiteral("session_title"), hit.session.title);
    item.insert(QStringLiteral("session_path"), hit.session.path);
    item.insert(QStringLiteral("source"), hit.source);
    item.insert(QStringLiteral("score"), hit.score);
    item.insert(QStringLiteral("snippet"), hit.snippet);
    item.insert(QStringLiteral("timestamp_utc"),
                hit.timestamp_utc.isValid() ? hit.timestamp_utc.toUTC().toString(Qt::ISODateWithMs)
                                            : QString());
    return item;
}

}  // namespace

QStringList AiSessionSearchToolHandler::toolNames() const {
    return {QString(kSessionSearchToolName)};
}

AiToolCallRequest AiSessionSearchToolHandler::policyRequest(const QString& tool_name,
                                                            const QJsonObject& arguments) const {
    AiToolCallRequest request;
    request.tool_name = tool_name;
    request.operation = QStringLiteral("search");
    request.command_preview = queryOf(arguments);
    return request;
}

void AiSessionSearchToolHandler::prepare(const QString& /*tool_name*/,
                                         const QJsonObject& arguments,
                                         const AiToolCallContext& context,
                                         AiToolPreparation* preparation) const {
    if (!context.session_store) {
        preparation->refusal =
            storeUnavailableResult().value(QStringLiteral("error_message")).toString();
        return;
    }
    preparation->refusal = requestError(arguments);
}

QJsonObject AiSessionSearchToolHandler::execute(const QString& /*tool_name*/,
                                                const AiToolCallContext& context,
                                                const QJsonObject& arguments,
                                                const AiToolPolicyDecision& /*decision*/) const {
    return search(context, arguments);
}

QString AiSessionSearchToolHandler::requestError(const QJsonObject& arguments) {
    return queryOf(arguments).isEmpty() ? QStringLiteral("sak_session_search requires query")
                                        : QString();
}

QJsonObject AiSessionSearchToolHandler::search(const AiToolCallContext& context,
                                               const QJsonObject& arguments) {
    if (!context.session_store) {
        return storeUnavailableResult();
    }
    const QString query = queryOf(arguments);
    const int max_results = std::clamp(
        arguments.value(QStringLiteral("max_results")).toInt(kDefaultMaxResults), 1, kMaxResults);
    QString error;
    const auto hits = context.session_store->searchSessions(query, max_results, &error);
    if (!error.isEmpty()) {
        QJsonObject result = toolError(error);
        result.insert(QStringLiteral("failure_class"), QStringLiteral("session_search_failed"));
        return result;
    }

    QJsonArray results;
    for (const auto& hit : hits) {
        results.append(hitJson(hit));
    }

    QJsonObject result;
    result.insert(QStringLiteral("success"), true);
    result.insert(QStringLiteral("operation"), QStringLiteral("search"));
    result.insert(QStringLiteral("query"), query);
    result.insert(QStringLiteral("result_count"), hits.size());
    result.insert(QStringLiteral("results"), results);
    return result;
}

}  // namespace sak::ai
