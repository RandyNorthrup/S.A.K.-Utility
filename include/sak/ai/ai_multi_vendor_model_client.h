// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_chat_spend.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_subagent_runner.h"
#include "sak/ai/ai_turn_history.h"
#include "sak/ai/openai_response_types.h"

#include <QString>
#include <QVector>

#include <functional>
#include <memory>

class QThread;

namespace sak::ai {

/// @brief Convert the generic model request while preserving untrusted text as user-role messages.
[[nodiscard]] OpenAIResponseRequest responseRequestFromModelRequest(
    const IAiModelClient::Request& request, bool enable_web_search);

/// @brief IAiModelClient adapter over ModelClient, for subagents (any vendor S.A.K. speaks).
///
/// Wraps the signal-based ModelClient in a synchronous invoke() backed by a short-lived worker
/// thread. The caller waits for completion while Qt network work stays on the worker event loop
/// instead of a nested caller loop. Suitable for subagent runners scheduled on worker threads
/// from the orchestrator. The request names its route (vendor and model); the credential comes
/// from the shared ModelCredentialSource when the request is sent.
///
/// A turn continues after its tool calls by previous_response_id where the vendor keeps the
/// conversation (OpenAI's API); for a vendor that keeps none the client replays the turn's own
/// items (TurnHistoryStore::replay), which it holds in memory for the one subagent turn.
///
/// It is not a QObject: it has no signals, and each turn's network objects live on that turn's
/// own worker thread.
class MultiVendorModelClient : public IAiModelClient {
public:
    /// @p vendors as for ModelClient: null means the built-in catalogue.
    explicit MultiVendorModelClient(std::shared_ptr<const ModelCredentialSource> credentials,
                                    const ModelVendorRegistry* vendors = nullptr);
    ~MultiVendorModelClient() override;
    MultiVendorModelClient(const MultiVendorModelClient&) = delete;
    MultiVendorModelClient& operator=(const MultiVendorModelClient&) = delete;
    MultiVendorModelClient(MultiVendorModelClient&&) = delete;
    MultiVendorModelClient& operator=(MultiVendorModelClient&&) = delete;

    void setEnableWebSearch(bool enabled);
    /// The prices the subagent's turns are costed with (the panel's book); null prices from the
    /// vendor rows and the catalogue alone.
    void setPriceBook(std::shared_ptr<ModelPriceBook> prices);
    /// The chat's dollar cap: a subagent's turns count against the chat that started it.
    void setSpendLedger(std::shared_ptr<ChatSpendLedger> spend);
#ifdef SAK_AI_TEST_HOOKS
    /// @brief Test-only (compiled only into tests that define SAK_AI_TEST_HOOKS): replaces
    ///        QThread::start for deterministic launch-failure tests.
    /// @note Set before invoke(); an empty function restores normal thread startup.
    void setThreadStarterForTesting(std::function<void(QThread&)> starter);
#endif  // SAK_AI_TEST_HOOKS

    [[nodiscard]] Response invoke(const Request& request, const CancellationToken& token) override;
    [[nodiscard]] Response continueWithToolOutputs(const Request& request,
                                                   const QString& response_id,
                                                   const QVector<AiSubagentToolOutput>& outputs,
                                                   const CancellationToken& token) override;

private:
    [[nodiscard]] Response runResponseRequest(const OpenAIResponseRequest& request,
                                              const CancellationToken& token);
    /// True when @p vendor_id keeps the conversation itself (previous_response_id).
    [[nodiscard]] bool vendorKeepsConversation(const QString& vendor_id) const;

    std::shared_ptr<const ModelCredentialSource> m_credentials;
    const ModelVendorRegistry* m_vendors{nullptr};
    std::shared_ptr<ModelPriceBook> m_prices;
    std::shared_ptr<ChatSpendLedger> m_spend;
    /// This subagent conversation's last reported request (the cap's input estimate, cap note 1),
    /// handed to the ModelClient of each of its requests.
    std::shared_ptr<ChatInputBaseline> m_input_baseline{std::make_shared<ChatInputBaseline>()};
    bool m_enable_web_search{false};
    std::function<void(QThread&)> m_thread_starter;
    /// This subagent turn so far, replayed to a vendor that keeps no conversation.
    QVector<TurnItem> m_turn;
};

}  // namespace sak::ai
