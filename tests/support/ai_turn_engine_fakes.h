// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file ai_turn_engine_fakes.h
/// @brief Scripted stand-ins for the turn engine's seams (ai_turn_seams.h, ai_model_requester.h),
/// for the engine's own tests: a model that answers from a script and records every request, a
/// composer that records every round, a vault gate the test answers, and a tool stage the test
/// settles. None of them sends, stores or runs anything.

#pragma once

#include "sak/ai/agent/ai_model_requester.h"
#include "sak/ai/agent/ai_turn_seams.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <QVector>

#include <expected>
#include <functional>
#include <optional>
#include <tuple>
#include <utility>

namespace sak::test {

/// One scripted model answer.
struct FakeModelAnswer {
    QStringList deltas;
    std::optional<sak::ai::OpenAIResponseResult> result;
    std::optional<sak::ai::ModelRequestFailure> failure;
    /// Held: nothing is answered until the test calls answerHeld().
    bool held{false};
    /// Retries announced before the answer: {attempt, max, delay}.
    QList<std::tuple<int, int, qint64>> retries;
};

/// A final text answer with @p id and @p text and a small usage.
inline FakeModelAnswer textAnswer(const QString& id, const QString& text) {
    sak::ai::OpenAIResponseResult result;
    result.id = id;
    result.output_text = text;
    result.usage.input_tokens = 10;
    result.usage.output_tokens = 5;
    result.usage.total_tokens = 15;
    return FakeModelAnswer{.deltas = {text}, .result = result, .failure = {}, .retries = {}};
}

/// An answer with @p calls (name + call id) and no text.
inline FakeModelAnswer callsAnswer(const QString& id,
                                   const QList<std::pair<QString, QString>>& calls,
                                   const QString& arguments = QStringLiteral("{}")) {
    sak::ai::OpenAIResponseResult result;
    result.id = id;
    result.usage.input_tokens = 10;
    result.usage.output_tokens = 5;
    result.usage.total_tokens = 15;
    for (const auto& [name, call_id] : calls) {
        result.function_calls.append({call_id, name, arguments});
    }
    return FakeModelAnswer{.deltas = {}, .result = result, .failure = {}, .retries = {}};
}

inline FakeModelAnswer failureAnswer(sak::ai::ModelRequestFailure failure) {
    return FakeModelAnswer{
        .deltas = {}, .result = {}, .failure = std::move(failure), .retries = {}};
}

/// The model: each start() takes the next scripted answer and plays it. Answers go out from
/// start() itself (as a request refused before sending does) unless the answer is held.
class FakeModelRequester final : public sak::ai::AiModelRequester {
public:
    void script(FakeModelAnswer answer) { m_script.append(std::move(answer)); }

    void start(const sak::ai::OpenAIResponseRequest& request) override {
        requests.append(request);
        running = true;
        if (m_script.isEmpty()) {
            failNow(QStringLiteral("TEST: no scripted answer"));
            return;
        }
        m_current = m_script.takeFirst();
        if (!m_current.held) {
            play();
        }
    }
    void cancel() override {
        if (running) {
            ++cancels;
        }
        running = false;
    }
    /// Answers the held request (deltas first, then the result or the failure).
    void answerHeld() {
        if (running) {
            play();
        }
    }
    /// Streams @p text into the held request.
    void deltaHeld(const QString& text) {
        if (running) {
            Q_EMIT textDelta(text);
        }
    }

    QList<sak::ai::OpenAIResponseRequest> requests;
    bool running{false};
    int cancels{0};

private:
    void play() {
        for (const auto& [attempt, max_attempts, delay] : m_current.retries) {
            Q_EMIT retrying(attempt, max_attempts, delay, QStringLiteral("busy"));
        }
        for (const QString& delta : m_current.deltas) {
            Q_EMIT textDelta(delta);
        }
        running = false;
        if (m_current.failure.has_value()) {
            Q_EMIT failed(*m_current.failure);
            return;
        }
        Q_EMIT completed(m_current.result.value_or(sak::ai::OpenAIResponseResult{}));
    }
    void failNow(const QString& message) {
        running = false;
        Q_EMIT failed(sak::ai::ModelRequestFailure{
            .stage = sak::ai::ModelRequestFailureStage::Route, .envelope = {}, .message = message});
    }

    QList<FakeModelAnswer> m_script;
    FakeModelAnswer m_current;
};

/// The composer: records each round and the settings it was composed with; the request carries
/// the model and the round's text so a test can read what was sent.
class FakeRequestComposer final : public sak::ai::IAiRequestComposer {
public:
    std::expected<sak::ai::OpenAIResponseRequest, QString> compose(
        const sak::ai::AiRoundInput& input, const sak::ai::AiTurnSettings& settings) override {
        rounds.append(input);
        round_settings.append(settings);
        if (!refusal.isEmpty()) {
            return std::unexpected(refusal);
        }
        sak::ai::OpenAIResponseRequest request;
        request.vendor_id = settings.selection.vendor_id;
        request.model = settings.selection.model_id;
        request.input = input.user_text;
        request.previous_response_id = input.previous_response_id;
        request.function_outputs = input.outputs;
        return request;
    }
    void recordResponse(const sak::ai::OpenAIResponseResult& result,
                        const sak::ai::AiTurnSettings& /*settings*/) override {
        responses.append(result.id);
    }
    void recordOutputs(const QVector<sak::ai::OpenAIFunctionOutput>& outputs) override {
        recorded_outputs.append(outputs);
    }

    QList<sak::ai::AiRoundInput> rounds;
    QList<sak::ai::AiTurnSettings> round_settings;
    QStringList responses;
    QList<QVector<sak::ai::OpenAIFunctionOutput>> recorded_outputs;
    QString refusal;
};

/// The vault: locked until the test answers the question the engine asked.
class FakeVaultGate final : public sak::ai::IAiVaultGate {
public:
    [[nodiscard]] bool needsUnlock() const override { return locked; }
    void requestUnlock(Done done) override {
        ++asked;
        m_done = std::move(done);
    }
    void withdraw() override {
        ++withdrawn;
        answer(false, QStringLiteral("The unlock dialog was closed."));
    }
    /// Answers the open question (once).
    void answer(bool unlocked, const QString& reason = {}) {
        Done done = std::exchange(m_done, {});
        if (unlocked) {
            locked = false;
        }
        if (done) {
            done(unlocked, reason);
        }
    }
    [[nodiscard]] bool isAsking() const { return static_cast<bool>(m_done); }

    bool locked{true};
    int asked{0};
    int withdrawn{0};

private:
    Done m_done;
};

/// The tool stage: records each round; the test settles it (settleAll) or lets Stop settle it.
class FakeToolStage final : public sak::ai::IAiToolStage {
public:
    void run(const sak::ai::AiToolRoundInput& round, PhaseSink phase, Done done) override {
        rounds.append(round);
        m_phase = std::move(phase);
        m_done = std::move(done);
        m_calls = round.calls;
        if (m_phase) {
            m_phase(sak::ai::AiToolPhase::Running);
        }
        if (settle_at_once) {
            settleAll(QStringLiteral("ok"));
        }
    }
    void stop(const QString& reason) override {
        ++stops;
        stop_reason = reason;
        if (!m_done || hold_stop) {
            return;  // hold_stop: the stopped calls settle later (settleStopped)
        }
        sak::ai::AiToolRoundResult result;
        result.complete = false;
        for (const auto& call : m_calls) {
            result.outputs.append({call.call_id, reason});
        }
        finishWith(result);
    }
    /// Settles every call of the running round with @p output.
    void settleAll(const QString& output) {
        sak::ai::AiToolRoundResult result;
        for (const auto& call : m_calls) {
            result.outputs.append({call.call_id, output});
        }
        finishWith(result);
    }
    /// Settles the round with exactly @p result (a test of a stage that misses an output).
    void finishWith(const sak::ai::AiToolRoundResult& result) {
        Done done = std::exchange(m_done, {});
        if (done) {
            done(result);
        }
    }
    /// Settles a held stop: every call canceled, the round incomplete.
    void settleStopped() {
        sak::ai::AiToolRoundResult result;
        result.complete = false;
        for (const auto& call : m_calls) {
            result.outputs.append({call.call_id, stop_reason});
        }
        finishWith(result);
    }
    [[nodiscard]] bool isRunning() const { return static_cast<bool>(m_done); }

    QList<sak::ai::AiToolRoundInput> rounds;
    bool settle_at_once{false};
    /// stop() records the stop but leaves the calls running until settleStopped().
    bool hold_stop{false};
    int stops{0};
    QString stop_reason;

private:
    PhaseSink m_phase;
    Done m_done;
    QVector<sak::ai::OpenAIFunctionCall> m_calls;
};

}  // namespace sak::test
