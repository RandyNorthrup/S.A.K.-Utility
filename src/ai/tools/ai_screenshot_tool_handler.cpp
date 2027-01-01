// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_screenshot_tool_handler.h"

#include "sak/ai/ai_artifact_store.h"

#include <QDateTime>

#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kScreenshotToolName{"take_screenshot"};

QString reasonOf(const QJsonObject& arguments) {
    return arguments.value(QStringLiteral("reason")).toString();
}

QJsonObject captureFailure(const QString& error_message) {
    QJsonObject result;
    result.insert(QStringLiteral("success"), false);
    result.insert(QStringLiteral("error_message"), error_message);
    return result;
}

QString noSessionError() {
    return QStringLiteral("No active AI session for screenshot");
}

}  // namespace

AiScreenshotToolHandler::AiScreenshotToolHandler(ScreenGrab grab) : m_grab(std::move(grab)) {}

QStringList AiScreenshotToolHandler::toolNames() const {
    return {QString(kScreenshotToolName)};
}

AiToolCallRequest AiScreenshotToolHandler::policyRequest(const QString& tool_name,
                                                         const QJsonObject& arguments) const {
    AiToolCallRequest request;
    request.tool_name = tool_name;
    request.operation = QStringLiteral("capture");
    request.command_preview = reasonOf(arguments);
    return request;
}

void AiScreenshotToolHandler::prepare(const QString& /*tool_name*/,
                                      const QJsonObject& /*arguments*/,
                                      const AiToolCallContext& context,
                                      AiToolPreparation* preparation) const {
    if (!aiToolArtifactStore(context)) {
        preparation->refusal = noSessionError();
    }
}

QJsonObject AiScreenshotToolHandler::execute(const QString& /*tool_name*/,
                                             const AiToolCallContext& context,
                                             const QJsonObject& arguments,
                                             const AiToolPolicyDecision& /*decision*/) const {
    return capture(context, reasonOf(arguments));
}

QJsonObject AiScreenshotToolHandler::capture(const AiToolCallContext& context,
                                             const QString& reason) const {
    const std::shared_ptr<const IAiArtifactStore> artifacts = aiToolArtifactStore(context);
    if (!artifacts) {
        return captureFailure(noSessionError());
    }
    if (!m_grab) {
        return captureFailure(QStringLiteral("No screen capture is wired for take_screenshot"));
    }
    const std::expected<ScreenCapture, QString> grabbed = m_grab();
    if (!grabbed) {
        return captureFailure(grabbed.error());
    }
    const QString filename =
        QStringLiteral("screenshot_%1.png")
            .arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd_HHmmsszzz")));
    QString error;
    const QString path =
        artifacts->writeArtifactFile(QStringLiteral("screenshots"), filename, grabbed->png, &error);
    if (path.isEmpty()) {
        return captureFailure(error);
    }
    QJsonObject result;
    result.insert(QStringLiteral("success"), true);
    result.insert(QStringLiteral("path"), path);
    result.insert(QStringLiteral("width"), grabbed->width);
    result.insert(QStringLiteral("height"), grabbed->height);
    result.insert(QStringLiteral("reason"), reason);
    context.reportArtifact(path);
    return result;
}

}  // namespace sak::ai
