// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file ai_chat_attachment_messages.cpp
/// @brief The host's attachment messages to the chat page (ai_webview_protocol.h): what the host
/// attached, what it refused, and the page's attachments cleared. Kept apart from
/// ai_webview_protocol.cpp, which holds the wire's shapes; each starts from its typed() helper
/// (aiTypedHostMessage).

#include "sak/ai_chat/ai_webview_protocol.h"

namespace sak::ai {

namespace {

void insertRequestId(QJsonObject& message, const QString& request_id) {
    if (!request_id.isEmpty()) {
        message.insert(QStringLiteral("requestId"), request_id);
    }
}

}  // namespace

QJsonObject aiAttachmentAddedMessage(const QString& id,
                                     const QString& name,
                                     const QString& media_type,
                                     qint64 size_bytes,
                                     const QString& request_id) {
    QJsonObject message = aiTypedHostMessage(host_message::kAttachmentAdded);
    message.insert(QStringLiteral("attachment"),
                   QJsonObject{
                       {QStringLiteral("id"), id},
                       {QStringLiteral("name"), name},
                       {QStringLiteral("mediaType"), media_type},
                       {QStringLiteral("sizeBytes"), static_cast<double>(size_bytes)},
                   });
    insertRequestId(message, request_id);
    return message;
}

QJsonObject aiAttachmentRejectedMessage(const QString& name,
                                        const QString& reason,
                                        const QString& request_id) {
    QJsonObject message = aiTypedHostMessage(host_message::kAttachmentRejected);
    message.insert(QStringLiteral("name"), name);
    message.insert(QStringLiteral("reason"), reason);
    insertRequestId(message, request_id);
    return message;
}

QJsonObject aiAttachmentsClearedMessage() {
    return aiTypedHostMessage(host_message::kAttachmentsCleared);
}

}  // namespace sak::ai
