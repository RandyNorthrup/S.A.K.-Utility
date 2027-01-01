// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_model_requester.h"

#include "sak/logger.h"

namespace sak::ai {

AiModelClientRequester::AiModelClientRequester(ModelClient* client, QObject* parent)
    : AiModelRequester(parent), m_client(client) {
    Q_ASSERT(client != nullptr);
    connect(client, &ModelClient::responseTextDelta, this, &AiModelClientRequester::onDelta);
    connect(client, &ModelClient::requestRetrying, this, &AiModelClientRequester::onRetrying);
    connect(client, &ModelClient::responseReady, this, &AiModelClientRequester::onReady);
    connect(client, &ModelClient::requestFailedDetail, this, &AiModelClientRequester::onFailed);
}

AiModelClientRequester::~AiModelClientRequester() {
    cancel();
}

void AiModelClientRequester::start(const OpenAIResponseRequest& request) {
    if (m_client.isNull()) {
        sak::logError("AI turn engine: the model client is gone; the request was not sent");
        Q_EMIT failed(ModelRequestFailure{
            .stage = ModelRequestFailureStage::Route,
            // NOLINTNEXTLINE(readability-trailing-comma) ; false positive: empty aggregate {}
            .envelope = {},
            .message = QStringLiteral("The AI model client is not available"),
        });
        return;
    }
    // Set before sending: the client may refuse the request before createResponse() returns.
    m_running = true;
    m_client->createResponse(request);
}

void AiModelClientRequester::cancel() {
    if (!m_running) {
        return;
    }
    m_running = false;
    if (!m_client.isNull()) {
        m_client->cancel();
    }
}

void AiModelClientRequester::onDelta(const QString& text) {
    if (m_running) {
        Q_EMIT textDelta(text);
    }
}

void AiModelClientRequester::onRetrying(int attempt,
                                        int max_attempts,
                                        qint64 delay_ms,
                                        const QString& reason) {
    if (m_running) {
        Q_EMIT retrying(attempt, max_attempts, delay_ms, reason);
    }
}

void AiModelClientRequester::onReady(const OpenAIResponseResult& result) {
    if (!m_running) {
        return;
    }
    m_running = false;
    Q_EMIT completed(result);
}

void AiModelClientRequester::onFailed(const ModelRequestFailure& failure) {
    if (!m_running) {
        return;
    }
    m_running = false;
    Q_EMIT failed(failure);
}

}  // namespace sak::ai
