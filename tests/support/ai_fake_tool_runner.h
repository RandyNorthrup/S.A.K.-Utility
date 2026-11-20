// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file ai_fake_tool_runner.h
/// @brief A scripted @ref sak::ai::IAiToolRunner for the tests of the runner's callers (the turn
/// engine, the Workflows engine). It runs nothing. Each accepted call settles with the result
/// scripted for its tool (by default an Output of {"success":true}), at once or, while runs are
/// held, when the test finishes it. Stop works as the contract says: a held call is interrupted,
/// settling Interrupted with the given reason. The exactly-once accounting is the contract's own
/// (IAiToolRunner), so a caller tested against this fake meets the same guarantee as against the
/// real runner. Every settlement is delivered from the event loop: a test spins it
/// (QTRY_COMPARE, QCoreApplication::processEvents) before it reads what was delivered.

#pragma once

#include "sak/ai/tools/ai_tool_runner.h"

#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>

namespace sak::test {

class AiFakeToolRunner final : public sak::ai::IAiToolRunner {
public:
    /// What one tool's calls settle with.
    struct Script {
        sak::ai::AiToolSettlementKind kind{sak::ai::AiToolSettlementKind::Output};
        /// The model-facing output text; empty: {"success":true} for an Output, else an error
        /// output naming the failure reason.
        QString output;
        QString visible_output;
        QString failure_reason;
        bool tool_reported_failure{false};
    };

    explicit AiFakeToolRunner(QObject* parent = nullptr) : IAiToolRunner(parent) {
        QObject::connect(this,
                         &IAiToolRunner::settled,
                         this,
                         [this](const sak::ai::AiToolSettlement& settlement) {
                             m_delivered.append(settlement);
                             ++m_delivery_counts[settlement.call.call_id];
                         });
    }

    /// Calls of @p tool_name settle with @p script.
    void scriptTool(const QString& tool_name, const Script& script) {
        m_scripts.insert(tool_name, script);
    }
    /// The tools whose calls count as changing the PC (AiToolSettlement::mutating).
    void setMutatingTools(const QSet<QString>& tool_names) { m_mutating_tools = tool_names; }
    /// While held, an accepted call stays running until finish() or a cancel.
    void setHoldRuns(bool hold) { m_hold_runs = hold; }

    /// Settles the held call @p call_id with its tool's script. False when it is not held.
    bool finish(const QString& call_id) {
        if (!m_held.contains(call_id)) {
            return false;
        }
        const sak::ai::AiToolRunRequest request = m_held.take(call_id);
        settle(scriptedSettlement(request));
        return true;
    }
    /// Streams @p text as output of the running call @p call_id.
    void emitOutput(const QString& call_id, const QString& text) {
        Q_EMIT outputDelta(call_id, text);
    }
    /// Reports @p text as a progress note of the running call @p call_id (reportNote: false,
    /// and nothing emitted, when that call is not running).
    bool emitNote(const QString& call_id, const QString& text) { return reportNote(call_id, text); }
    /// Hands @p settlement to the contract as the runner's own report, so a test can try a
    /// second or unknown settlement and see it refused.
    void settleForTest(const sak::ai::AiToolSettlement& settlement) { settle(settlement); }

    /// prepare() reads nothing unless scripted (scriptPreparation): a mutating tool
    /// (setMutatingTools) is shell-class and runs alone, any other tool is a parallel read; a tool
    /// scripted with setRefusedTool is refused.
    [[nodiscard]] sak::ai::AiToolPreparation prepare(
        const sak::ai::OpenAIFunctionCall& call,
        const sak::ai::AiToolCallContext& /*context*/) const override {
        if (const auto scripted = m_preparations.constFind(call.name);
            scripted != m_preparations.cend()) {
            return *scripted;
        }
        sak::ai::AiToolPreparation preparation;
        preparation.refusal = m_refused_tools.value(call.name);
        preparation.mutating = m_mutating_tools.contains(call.name);
        preparation.parallel_read = !preparation.mutating;
        preparation.query.tool_name = call.name;
        preparation.query.tool_class = preparation.mutating ? sak::ai::AiToolClass::Shell
                                                            : sak::ai::AiToolClass::Read;
        preparation.query.policy_decision.allowed = true;
        preparation.query.policy_decision.risky_change = preparation.mutating;
        preparation.subject.kind = QStringLiteral("tool");
        preparation.subject.tool_name = call.name;
        preparation.subject.command = call.arguments_json;
        return preparation;
    }
    /// prepare() returns @p preparation, exactly as given, for every call of @p tool_name: the
    /// caller's test sets the refusal, the permission query (catastrophic, lease, elevation and
    /// the rest), mutating and parallel_read it wants its judge path to see. It wins over
    /// setMutatingTools and setRefusedTool for that tool.
    void scriptPreparation(const QString& tool_name,
                           const sak::ai::AiToolPreparation& preparation) {
        m_preparations.insert(tool_name, preparation);
    }
    /// prepare() refuses calls of @p tool_name with @p refusal.
    void setRefusedTool(const QString& tool_name, const QString& refusal) {
        m_refused_tools.insert(tool_name, refusal);
    }

    bool cancel(const QString& call_id, const QString& reason) override {
        if (!m_held.contains(call_id)) {
            return false;
        }
        const sak::ai::AiToolRunRequest request = m_held.take(call_id);
        settle(stoppedSettlement(request, reason));
        return true;
    }
    qsizetype cancelAll(const QString& reason) override {
        const QList<QString> call_ids = m_held_order;
        qsizetype stopped = 0;
        for (const QString& call_id : call_ids) {
            if (cancel(call_id, reason)) {
                ++stopped;
            }
        }
        return stopped;
    }

    /// Every request start() received, in order.
    [[nodiscard]] const QList<sak::ai::AiToolRunRequest>& startedRequests() const {
        return m_started;
    }
    /// Every settlement delivered through settled(), in order.
    [[nodiscard]] const QList<sak::ai::AiToolSettlement>& deliveredSettlements() const {
        return m_delivered;
    }
    /// How many times settled() was delivered for @p call_id (one for a correct runner).
    [[nodiscard]] int deliveryCount(const QString& call_id) const {
        return m_delivery_counts.value(call_id, 0);
    }
    [[nodiscard]] bool isHeld(const QString& call_id) const { return m_held.contains(call_id); }

protected:
    void start(const sak::ai::AiToolRunRequest& request) override {
        m_started.append(request);
        if (m_hold_runs) {
            m_held.insert(request.call.call_id, request);
            m_held_order.append(request.call.call_id);
            return;
        }
        settle(scriptedSettlement(request));
    }

private:
    [[nodiscard]] sak::ai::AiToolSettlement baseSettlement(
        const sak::ai::AiToolRunRequest& request) {
        m_held_order.removeAll(request.call.call_id);
        sak::ai::AiToolSettlement settlement;
        settlement.call = request.call;
        settlement.item_id = request.item_id;
        settlement.turn_id = request.turn_id;
        settlement.mutating = m_mutating_tools.contains(request.call.name);
        settlement.started = true;
        return settlement;
    }

    [[nodiscard]] sak::ai::AiToolSettlement scriptedSettlement(
        const sak::ai::AiToolRunRequest& request) {
        const Script script = m_scripts.value(request.call.name, Script{});
        sak::ai::AiToolSettlement settlement = baseSettlement(request);
        settlement.kind = script.kind;
        settlement.visible_output = script.visible_output;
        settlement.failure_reason = script.failure_reason;
        settlement.tool_reported_failure = script.tool_reported_failure;
        settlement.started = script.kind != sak::ai::AiToolSettlementKind::Cancelled;
        settlement.output.call_id = request.call.call_id;
        if (!script.output.isEmpty()) {
            settlement.output.output = script.output;
        } else if (script.kind == sak::ai::AiToolSettlementKind::Output) {
            settlement.output.output = QStringLiteral("{\"success\":true}");
        } else {
            settlement.output = sak::ai::aiToolErrorOutput(request.call, script.failure_reason);
        }
        return settlement;
    }

    [[nodiscard]] sak::ai::AiToolSettlement stoppedSettlement(
        const sak::ai::AiToolRunRequest& request, const QString& reason) {
        sak::ai::AiToolSettlement settlement = baseSettlement(request);
        settlement.kind = sak::ai::AiToolSettlementKind::Interrupted;
        settlement.failure_reason = reason;
        settlement.output = sak::ai::aiToolErrorOutput(
            request.call, reason, QJsonObject{{QStringLiteral("interrupted"), true}});
        return settlement;
    }

    QHash<QString, Script> m_scripts;
    QSet<QString> m_mutating_tools;
    QHash<QString, QString> m_refused_tools;
    QHash<QString, sak::ai::AiToolPreparation> m_preparations;
    bool m_hold_runs{false};
    QHash<QString, sak::ai::AiToolRunRequest> m_held;
    QList<QString> m_held_order;
    QList<sak::ai::AiToolRunRequest> m_started;
    QList<sak::ai::AiToolSettlement> m_delivered;
    QHash<QString, int> m_delivery_counts;
};

}  // namespace sak::test
