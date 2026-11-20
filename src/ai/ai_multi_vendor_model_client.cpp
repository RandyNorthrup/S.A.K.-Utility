// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_multi_vendor_model_client.h"

#include "sak/ai/ai_model_client.h"
#include "sak/layout_constants.h"

#include <QSemaphore>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <memory>
#include <utility>

namespace sak::ai {

namespace {

constexpr int kModelInvokeTimeoutMs = 300'000;
constexpr int kCancellationPollIntervalMs = sak::kTimerPollingFastMs;
// Grace added to the semaphore wait beyond the invoke timeout. The worker's own timeout timer
// releases the semaphore within kModelInvokeTimeoutMs on every normal path; the grace only
// matters if the worker thread failed to START (QThread::start can fail under resource
// exhaustion), in which case an unconditional acquire would deadlock forever.
constexpr int kSemaphoreWaitGraceMs = 30'000;
constexpr auto kThreadStartFailure = "Model invocation worker thread failed to start";

struct ModelInvokeState {
    OpenAIResponseResult m_result;
    QString m_error;
    bool m_got_response{false};
    bool m_got_failure{false};
    bool m_timed_out{false};
};

bool tokenCancelled(const CancellationToken& token) {
    return token.isValid() && token.isCancellationRequested();
}

QString combinedInput(const IAiModelClient::Request& request) {
    QString input = request.objective.trimmed();
    if (!request.context.isEmpty()) {
        if (!input.isEmpty()) {
            input += QStringLiteral("\n\n");
        }
        input += request.context;
    }
    return input;
}

OpenAIResponseRequest buildResponseRequest(const IAiModelClient::Request& request,
                                           bool enable_web_search) {
    OpenAIResponseRequest req;
    req.vendor_id = request.vendor_id;
    req.model = request.model;
    req.instructions = request.system_instructions;
    req.input = combinedInput(request);
    for (const auto& message : request.untrusted_user_messages) {
        req.untrusted_input_messages.append(
            {.role = OpenAIInputMessageRole::User, .text = message});
    }
    req.reasoning_effort = request.reasoning_effort;
    req.safety_identifier = request.safety_identifier;
    req.enable_web_search = enable_web_search;
    // Local tools are only offered when the subagent opted in (an executor is
    // wired and its policy permits execution); the runner sets this per task.
    req.enable_local_tools = request.enable_local_tools;
    return req;
}

IAiModelClient::Response modelResponseFromState(const ModelInvokeState& state,
                                                const CancellationToken& token) {
    IAiModelClient::Response response;
    if (tokenCancelled(token)) {
        response.error_message = token.cancelReason();
        return response;
    }
    if (state.m_got_response) {
        response.success = true;
        response.text = state.m_result.output_text;
        response.usage = state.m_result.usage;
        response.response_id = state.m_result.id;
        response.tool_calls.reserve(state.m_result.function_calls.size());
        for (const auto& call : state.m_result.function_calls) {
            response.tool_calls.append({
                .call_id = call.call_id,
                .name = call.name,
                .arguments_json = call.arguments_json,
            });
        }
        return response;
    }
    if (state.m_got_failure) {
        response.error_message = state.m_error;
        return response;
    }
    if (state.m_timed_out) {
        response.error_message =
            QStringLiteral("Model invocation timed out after %1 ms").arg(kModelInvokeTimeoutMs);
        return response;
    }
    response.error_message = QStringLiteral("Model invocation returned no result");
    return response;
}

void joinWorkerAndRecordTimeout(QThread& network_thread,
                                QSemaphore& done,
                                ModelInvokeState& state) {
    // Timed acquire so a failed thread start (finish() never runs) cannot deadlock forever.
    const bool signalled = done.tryAcquire(1, kModelInvokeTimeoutMs + kSemaphoreWaitGraceMs);
    network_thread.quit();
    network_thread.wait();  // SAK-ALLOW-BLOCKING: stack QThread, quit() sent; join mandatory

    // Record the acquire-timeout ONLY after the join. Writing `state` from this thread while
    // a worker handler might still be writing the same fields would be a data race; once
    // wait() returns no worker code can run, so this write is ordered after every worker
    // write. Guard on the terminal flags so a result that landed at the boundary still wins.
    if (!signalled && !state.m_got_response && !state.m_got_failure && !state.m_timed_out) {
        state.m_timed_out = true;
    }
}

void startNetworkThread(QThread& thread) {
    thread.start();
}

/// What the worker sends, and where it finds the vendor and its credential.
struct ModelInvokeRoute {
    const OpenAIResponseRequest* request{nullptr};
    std::shared_ptr<const ModelCredentialSource> credentials;
    const ModelVendorRegistry* vendors{nullptr};
    std::shared_ptr<ModelPriceBook> prices;
    std::shared_ptr<ChatSpendLedger> spend;
    std::shared_ptr<ChatInputBaseline> input_baseline;
};

void beginResponseRequest(QThread& network_thread,
                          QSemaphore& done,
                          ModelInvokeState& state,
                          const ModelInvokeRoute& route,
                          const CancellationToken& token) {
    auto* worker = new QObject;
    QObject::connect(&network_thread, &QThread::finished, worker, &QObject::deleteLater);
    auto* client = new ModelClient(route.credentials, route.vendors, worker);
    client->setPriceBook(route.prices);
    client->setSpendLedger(route.spend);
    client->setInputBaseline(route.input_baseline);
    auto* cancel_timer = new QTimer(worker);
    auto* timeout_timer = new QTimer(worker);
    cancel_timer->setInterval(kCancellationPollIntervalMs);
    timeout_timer->setSingleShot(true);
    const auto completed = std::make_shared<std::atomic_bool>(false);
    const auto finish = [&network_thread, &done, client, completed] {
        bool expected = false;
        if (!completed->compare_exchange_strong(expected, true)) {
            return;
        }
        client->cancel();
        done.release();
        network_thread.quit();
    };
    QObject::connect(client,
                     &ModelClient::responseReady,
                     worker,
                     [&state, finish](const OpenAIResponseResult& result) {
                         state.m_result = result;
                         state.m_got_response = true;
                         finish();
                     });
    QObject::connect(client,
                     &ModelClient::requestFailed,
                     worker,
                     [&state, finish](const QString& error_message) {
                         state.m_error = error_message;
                         state.m_got_failure = true;
                         finish();
                     });
    QObject::connect(cancel_timer, &QTimer::timeout, worker, [&token, finish] {
        if (tokenCancelled(token)) {
            finish();
        }
    });
    QObject::connect(timeout_timer, &QTimer::timeout, worker, [&state, finish] {
        state.m_timed_out = true;
        finish();
    });
    cancel_timer->start();
    timeout_timer->start(kModelInvokeTimeoutMs);
    client->createResponse(*route.request);
}

}  // namespace

OpenAIResponseRequest responseRequestFromModelRequest(const IAiModelClient::Request& request,
                                                      bool enable_web_search) {
    return buildResponseRequest(request, enable_web_search);
}

MultiVendorModelClient::MultiVendorModelClient(
    std::shared_ptr<const ModelCredentialSource> credentials, const ModelVendorRegistry* vendors)
    : m_credentials(std::move(credentials))
    , m_vendors(vendors)
    , m_thread_starter(startNetworkThread) {}

MultiVendorModelClient::~MultiVendorModelClient() = default;

void MultiVendorModelClient::setEnableWebSearch(bool enabled) {
    m_enable_web_search = enabled;
}

void MultiVendorModelClient::setPriceBook(std::shared_ptr<ModelPriceBook> prices) {
    m_prices = std::move(prices);
}

void MultiVendorModelClient::setSpendLedger(std::shared_ptr<ChatSpendLedger> spend) {
    m_spend = std::move(spend);
}

#ifdef SAK_AI_TEST_HOOKS
void MultiVendorModelClient::setThreadStarterForTesting(std::function<void(QThread&)> starter) {
    m_thread_starter = starter ? std::move(starter) : startNetworkThread;
}
#endif  // SAK_AI_TEST_HOOKS

bool MultiVendorModelClient::vendorKeepsConversation(const QString& vendor_id) const {
    const ModelVendorRegistry* vendors = m_vendors;
    if (vendors == nullptr) {
        const auto& builtin = ModelVendorRegistry::builtin();
        vendors = builtin ? &*builtin : nullptr;
    }
    const ModelVendorPreset* vendor = vendors == nullptr ? nullptr
                                                         : vendors->vendor(vendor_id.trimmed());
    // An unknown vendor is refused by ModelClient when the request is sent; which way it would
    // have continued does not matter.
    return vendor == nullptr || vendor->server_side_state;
}

IAiModelClient::Response MultiVendorModelClient::runResponseRequest(
    const OpenAIResponseRequest& request, const CancellationToken& token) {
    if (tokenCancelled(token)) {
        Response response;
        response.error_message = token.cancelReason();
        return response;
    }

    ModelInvokeState state;
    QSemaphore done;
    QThread network_thread;
    std::atomic_bool start_observed{false};
    QObject::connect(
        &network_thread,
        &QThread::started,
        &network_thread,
        [&] {
            start_observed.store(true, std::memory_order_release);
            beginResponseRequest(network_thread,
                                 done,
                                 state,
                                 {
                                     .request = &request,
                                     .credentials = m_credentials,
                                     .vendors = m_vendors,
                                     .prices = m_prices,
                                     .spend = m_spend,
                                     .input_baseline = m_input_baseline,
                                 },
                                 token);
        },
        Qt::DirectConnection);
    m_thread_starter(network_thread);
    if (!network_thread.isRunning() && !start_observed.load(std::memory_order_acquire)) {
        state.m_error = QString::fromLatin1(kThreadStartFailure);
        state.m_got_failure = true;
        return modelResponseFromState(state, token);
    }
    joinWorkerAndRecordTimeout(network_thread, done, state);
    // The worker has joined, so its writes to state are complete.
    if (state.m_got_response && !tokenCancelled(token)) {
        m_turn += TurnHistoryStore::responseTurn(state.m_result, request.vendor_id, request.model);
    }

    return modelResponseFromState(state, token);
}

IAiModelClient::Response MultiVendorModelClient::invoke(const Request& request,
                                                        const CancellationToken& token) {
    const OpenAIResponseRequest req = responseRequestFromModelRequest(request, m_enable_web_search);
    m_turn.clear();
    if (!req.input.trimmed().isEmpty()) {
        m_turn = TurnHistoryStore::userTurn(req.input, {});
    }
    return runResponseRequest(req, token);
}

IAiModelClient::Response MultiVendorModelClient::continueWithToolOutputs(
    const Request& request,
    const QString& response_id,
    const QVector<AiSubagentToolOutput>& outputs,
    const CancellationToken& token) {
    OpenAIResponseRequest req = responseRequestFromModelRequest(request, m_enable_web_search);
    req.input.clear();
    QVector<OpenAIFunctionOutput> function_outputs;
    function_outputs.reserve(outputs.size());
    for (const auto& output : outputs) {
        function_outputs.append({.call_id = output.call_id, .output = output.output_json});
    }
    if (vendorKeepsConversation(req.vendor_id)) {
        // Resume the same server-side turn: reference the prior response and submit
        // the executed tool outputs, without re-sending the original input.
        req.previous_response_id = response_id;
        req.function_outputs = std::move(function_outputs);
        return runResponseRequest(req, token);
    }
    // The vendor keeps nothing: send the turn so far, its calls answered by these outputs.
    m_turn += TurnHistoryStore::functionOutputs(function_outputs);
    req.history = TurnHistoryStore::replay(m_turn, req.vendor_id, req.model);
    return runResponseRequest(req, token);
}

}  // namespace sak::ai
