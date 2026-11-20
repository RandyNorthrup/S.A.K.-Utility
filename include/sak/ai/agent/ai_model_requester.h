// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_model_client.h"
#include "sak/ai/openai_response_types.h"

#include <QObject>
#include <QPointer>
#include <QString>

#include <cstdint>

/// @file ai_model_requester.h
/// @brief The turn engine's one model request at a time: the seam between AiTurnLoop and L4c's
/// ModelClient (docs/AI_HARNESS_PORT_PLAN.md 4.2).
///
/// start() sends one request. Exactly one of completed() or failed() follows, unless cancel()
/// comes first, after which nothing more is emitted for that request. Either may come before
/// start() returns (a request refused before it is sent). textDelta() carries text for display
/// only; tool calls come only from completed()'s whole response (L4c D11). retrying() is a retry
/// the transport is about to make. The request never carries a key: ModelClient fetches the
/// credential as it sends, and ChatSpendLedger is checked there before every request.

namespace sak::ai {

class AiModelRequester : public QObject {
    Q_OBJECT

public:
    explicit AiModelRequester(QObject* parent = nullptr) : QObject(parent) {}
    ~AiModelRequester() override = default;
    AiModelRequester(const AiModelRequester&) = delete;
    AiModelRequester& operator=(const AiModelRequester&) = delete;
    AiModelRequester(AiModelRequester&&) = delete;
    AiModelRequester& operator=(AiModelRequester&&) = delete;

    virtual void start(const OpenAIResponseRequest& request) = 0;
    /// Stops the running request; nothing more is emitted for it. Nothing when idle.
    virtual void cancel() = 0;

Q_SIGNALS:
    void textDelta(const QString& text);
    void retrying(int attempt, int max_attempts, qint64 delay_ms, const QString& reason);
    void completed(const sak::ai::OpenAIResponseResult& result);
    void failed(const sak::ai::ModelRequestFailure& failure);
};

/// The product requester: L4c's ModelClient (not owned; it must outlive this or be destroyed
/// first, which ends the request). Its requestFailedDetail(), requestRetrying(), responseReady()
/// and responseTextDelta() become this seam's signals while a request of this requester runs;
/// anything the client emits for a request it no longer runs (one canceled, one another caller
/// started) is dropped.
class AiModelClientRequester final : public AiModelRequester {
    Q_OBJECT

public:
    explicit AiModelClientRequester(ModelClient* client, QObject* parent = nullptr);
    ~AiModelClientRequester() override;
    AiModelClientRequester(const AiModelClientRequester&) = delete;
    AiModelClientRequester& operator=(const AiModelClientRequester&) = delete;
    AiModelClientRequester(AiModelClientRequester&&) = delete;
    AiModelClientRequester& operator=(AiModelClientRequester&&) = delete;

    void start(const OpenAIResponseRequest& request) override;
    void cancel() override;

private:
    void onDelta(const QString& text);
    void onRetrying(int attempt, int max_attempts, qint64 delay_ms, const QString& reason);
    void onReady(const sak::ai::OpenAIResponseResult& result);
    void onFailed(const sak::ai::ModelRequestFailure& failure);

    QPointer<ModelClient> m_client;
    bool m_running{false};
};

}  // namespace sak::ai
