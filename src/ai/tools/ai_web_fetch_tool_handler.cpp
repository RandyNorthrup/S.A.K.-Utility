// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_web_fetch_tool_handler.h"

#include "sak/logger.h"

#include <QUrl>

#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kWebFetchToolName{"web_fetch"};
constexpr QLatin1StringView kWebFetchOperation{"fetch"};
constexpr QLatin1StringView kWebFetchSubjectKind{"web_fetch"};

QString urlArgument(const QJsonObject& arguments) {
    return arguments.value(QStringLiteral("url")).toString();
}

}  // namespace

AiWebFetchToolHandler::AiWebFetchToolHandler() : m_fetcher(aiSystemWebFetchDeps()) {}

AiWebFetchToolHandler::AiWebFetchToolHandler(AiWebFetchDeps deps) : m_fetcher(std::move(deps)) {}

QStringList AiWebFetchToolHandler::toolNames() const {
    return {QString(kWebFetchToolName)};
}

AiToolCallRequest AiWebFetchToolHandler::policyRequest(const QString& tool_name,
                                                       const QJsonObject& arguments) const {
    AiToolCallRequest request;
    request.tool_name = tool_name;
    request.operation = QString(kWebFetchOperation);
    request.command_preview = urlArgument(arguments);
    return request;
}

void AiWebFetchToolHandler::prepare(const QString& /*tool_name*/,
                                    const QJsonObject& arguments,
                                    const AiToolCallContext& /*context*/,
                                    AiToolPreparation* preparation) const {
    const AiWebFetchUrlCheck checked = checkAiWebFetchUrl(urlArgument(arguments));
    if (checked.failure) {
        sak::logWarning("web_fetch refused a URL before it was judged ({})",
                        aiWebFetchRefusalId(checked.failure->kind).toStdString());
        preparation->refusal = checked.failure->reason;
        return;
    }
    preparation->query.rule_key = aiWebFetchApprovalHost(checked.url);
    preparation->subject.kind = QString(kWebFetchSubjectKind);
    preparation->subject.host = checked.host;
    preparation->subject.target = checked.url.toString(QUrl::FullyEncoded);
}

QJsonObject AiWebFetchToolHandler::execute(const QString& /*tool_name*/,
                                           const AiToolCallContext& context,
                                           const QJsonObject& arguments,
                                           const AiToolPolicyDecision& /*decision*/) const {
    const AiWebFetchOutcome outcome =
        m_fetcher.fetch(urlArgument(arguments),
                        context.cancelCheck(),
                        [&context](const QString& text) { context.reportNote(text); });
    return resultFor(outcome);
}

QJsonObject AiWebFetchToolHandler::resultFor(const AiWebFetchOutcome& outcome) {
    switch (outcome.kind) {
    case AiWebFetchOutcome::Kind::Page:
        return QJsonObject{
            {QStringLiteral("success"), true},
            {QStringLiteral("url"), outcome.page.url},
            {QStringLiteral("final_url"), outcome.page.final_url},
            {QStringLiteral("status"), outcome.page.status},
            {QStringLiteral("content_type"), outcome.page.content_type},
            {QStringLiteral("bytes"), static_cast<double>(outcome.page.bytes)},
            {QStringLiteral("truncated"), outcome.page.truncated},
            {QStringLiteral("content"), outcome.text},
        };
    case AiWebFetchOutcome::Kind::Moved:
        return QJsonObject{
            {QStringLiteral("success"), true},
            {QStringLiteral("moved"), true},
            {QStringLiteral("location"), outcome.location},
            {QStringLiteral("content"), outcome.text},
        };
    case AiWebFetchOutcome::Kind::Failed:
        break;
    }
    return QJsonObject{
        {QStringLiteral("success"), false},
        {QStringLiteral("refusal"), aiWebFetchRefusalId(outcome.failure.kind)},
        {QStringLiteral("error_message"), outcome.failure.reason},
    };
}

}  // namespace sak::ai
