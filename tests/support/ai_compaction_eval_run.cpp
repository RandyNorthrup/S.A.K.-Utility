// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// One task on one arm of the paired evaluation (ai_compaction_eval.h): a fresh chat in its own
// folder with the product's turn engine, composer, scheduler, approval service and context stage,
// the task's seeded tools, every card allowed once, the user's messages sent one turn at a time,
// and the verifier's facts read from the last answer.

#include "ai_compaction_eval_run.h"

#include "sak/ai/agent/ai_agent_session_engine.h"
#include "sak/ai/agent/ai_compaction.h"
#include "sak/ai/agent/ai_tool_scheduler.h"
#include "sak/ai/agent/ai_turn_request_composer.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_credential_store.h"
#include "sak/ai/approval/ai_approval_service.h"
#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/ai/tools/ai_tool_runner.h"

#include <QDir>
#include <QEventLoop>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace sak::test::eval {

namespace {

constexpr QLatin1StringView kTimedOut{"timedOut"};

bool matches(const QString& pattern, const QString& text) {
    return QRegularExpression(pattern, QRegularExpression::CaseInsensitiveOption)
        .match(text)
        .hasMatch();
}

/// The task's tools: a call is answered from its seeds (tool and argument pattern), the same for
/// every arm; nothing runs. Shell tools are shell-class (an approval card asks), others read.
class EvalSeededToolRunner final : public ai::IAiToolRunner {
public:
    explicit EvalSeededToolRunner(const EvalTask& task) : m_task(task) {}

    [[nodiscard]] ai::AiToolPreparation prepare(
        const ai::OpenAIFunctionCall& call,
        const ai::AiToolCallContext& /*context*/) const override {
        ai::AiToolPreparation preparation;
        const bool shell = call.name == QLatin1String("run_powershell") ||
                           call.name == QLatin1String("run_cmd");
        preparation.mutating = shell;
        preparation.parallel_read = !shell;
        preparation.query.tool_name = call.name;
        preparation.query.tool_class = shell ? ai::AiToolClass::Shell : ai::AiToolClass::Read;
        preparation.query.policy_decision.allowed = true;
        preparation.subject.kind = QStringLiteral("tool");
        preparation.subject.tool_name = call.name;
        preparation.subject.command = call.arguments_json;
        return preparation;
    }
    bool cancel(const QString& /*call_id*/, const QString& /*reason*/) override { return false; }
    qsizetype cancelAll(const QString& /*reason*/) override { return 0; }

    [[nodiscard]] const QVector<ai::OpenAIFunctionCall>& calls() const noexcept { return m_calls; }

protected:
    void start(const ai::AiToolRunRequest& request) override {
        m_calls.append(request.call);
        ai::AiToolSettlement settlement;
        settlement.call = request.call;
        settlement.item_id = request.item_id;
        settlement.turn_id = request.turn_id;
        settlement.kind = ai::AiToolSettlementKind::Output;
        settlement.started = true;
        settlement.output.call_id = request.call.call_id;
        settlement.output.output = outputFor(request.call);
        settlement.visible_output = settlement.output.output;
        settle(settlement);
    }

private:
    [[nodiscard]] QString outputFor(const ai::OpenAIFunctionCall& call) const {
        for (const EvalSeed& seed : m_task.seeds) {
            if (seed.tool == call.name && matches(seed.pattern, call.arguments_json)) {
                return seed.output;
            }
        }
        return m_task.unmatched_output;
    }

    const EvalTask& m_task;
    QVector<ai::OpenAIFunctionCall> m_calls;
};

/// What the model was asked and answered over the run (summaries included).
struct Usage {
    int requests{0};
    qint64 input_tokens{0};
    qint64 cached_tokens{0};
    qint64 output_tokens{0};
    ai::PicoUsd cost{0};
};

}  // namespace

class EvalRun::Rig {
public:
    Rig(const EvalTask& task, const EvalArm& arm, const EvalRunDeps& deps, const QString& folder)
        : m_task(task)
        , m_deps(deps)
        , m_runner(task)
        , m_store(std::make_shared<ai::ConversationStore>(folder))
        , m_store_ok(m_store->startSession(task.id))
        , m_ledger(deps.make_ledger ? deps.make_ledger() : nullptr)
        , m_model(deps.make_requester(m_ledger)) {
        QObject::connect(m_model.get(),
                         &ai::AiModelRequester::completed,
                         [this](const ai::OpenAIResponseResult& result) {
                             ++m_usage.requests;
                             m_usage.input_tokens += result.usage.input_tokens;
                             m_usage.cached_tokens += result.usage.cached_input_tokens;
                             m_usage.output_tokens += result.usage.output_tokens;
                             m_usage.cost += result.usage.cost_pico_usd.value_or(0);
                         });
        QObject::connect(m_model.get(),
                         &ai::AiModelRequester::failed,
                         [this](const ai::ModelRequestFailure&) { ++m_usage.requests; });
        m_approvals = std::make_unique<ai::AiApprovalService>(
            [] { return ai::AiApprovalContext{.mode = ai::AiAccessMode::AssistedFullAccess}; });
        build(arm);
    }

    ~Rig() {
        m_session.reset();
        m_compaction.reset();
        m_scheduler.reset();
        m_composer.reset();
    }

    [[nodiscard]] EvalTaskResult run(int turn_timeout_ms);

private:
    void build(const EvalArm& arm);
    void onEvent(const ai::AiAgentEvent& event);
    void allowOnce(const QString& approval_id);
    void onItemCompleted(const ai::AiTranscriptItem& item);
    [[nodiscard]] bool sendAndWait(const QString& text, int timeout_ms);
    void noteFailedTurn(EvalTaskResult* result) const;
    void judge(EvalTaskResult* result) const;

    const EvalTask& m_task;
    const EvalRunDeps& m_deps;
    EvalSeededToolRunner m_runner;
    std::shared_ptr<ai::ConversationStore> m_store;
    bool m_store_ok{false};
    /// This run's chat spend ledger (EvalRunDeps::make_ledger), kept for the run's lifetime.
    EvalRunDeps::Ledger m_ledger;
    std::unique_ptr<ai::AiModelRequester> m_model;
    std::unique_ptr<ai::AiApprovalService> m_approvals;
    std::unique_ptr<ai::AiTurnRequestComposer> m_composer;
    std::unique_ptr<ai::AiToolScheduler> m_scheduler;
    std::unique_ptr<ai::AiCompaction> m_compaction;
    std::unique_ptr<ai::AiAgentSession> m_session;
    Usage m_usage;
    QString m_waiting_turn;
    QString m_last_terminal;
    QString m_last_error_kind;
    QString m_last_reason;
    QString m_last_answer;
    int m_approvals_given{0};
    int m_compactions{0};
    int m_recalls{0};
    qint64 m_packed{0};
};

void EvalRun::Rig::build(const EvalArm& arm) {
    const auto vendor_for = m_deps.vendor_for;
    m_composer = std::make_unique<ai::AiTurnRequestComposer>(ai::AiTurnRequestComposerDeps{
        .store = m_store,
        .vendor_for = vendor_for,
        .prompt_input =
            [](ai::AiAccessMode mode) {
                return ai::AiSystemPromptInput{.mode = mode,
                                               .today = QStringLiteral("2026-11-25"),
                                               .workflow_catalog = {},
                                               .skill_catalog = {},
                                               .context_notes = {},
                                               .session_memory = {}};
            },
        .context = {},
        .session_tools = {},
    });
    m_scheduler = std::make_unique<ai::AiToolScheduler>(ai::AiToolSchedulerDeps{
        .runner = &m_runner,
        .approvals = m_approvals.get(),
        .context_for = [](const ai::AiToolRoundInput&) { return ai::AiToolCallContext{}; },
        .new_id = [] { return QUuid::createUuid().toString(QUuid::WithoutBraces); },
        .emit_event = [this](const ai::AiAgentEvent& event) { m_session->emitStageEvent(event); },
    });
    ai::AiTurnRequestComposer* composer = m_composer.get();
    const qint64 window = m_deps.window_tokens;
    const bool automatic = arm.automatic_compaction;
    const std::optional<ai::ModelPriceCard> price = m_deps.price;
    m_compaction = std::make_unique<ai::AiCompaction>(ai::AiCompactionDeps{
        .model = m_model.get(),
        .store = m_store,
        .base_request =
            [composer](const ai::AiTurnSettings& s) { return composer->baseRequest(s); },
        .window_tokens = [window](const ai::AiTurnSettings&) -> std::optional<qint64> {
            return window;
        },
        .price_card = [price](const ai::AiTurnSettings&) { return price; },
        .auto_enabled = [automatic] { return automatic; },
        .new_id = [] { return QUuid::createUuid().toString(QUuid::WithoutBraces); },
        .take_packed_tokens = [composer] { return composer->takePackedTokensAvoided(); },
    });
    const ai::AiTurnSettings settings{
        .selection = ai::ModelSelectionValue{.vendor_id = m_deps.vendor_id,
                                             .model_id = m_deps.model_id,
                                             .effort = m_deps.effort},
        .mode = ai::AiAccessMode::AssistedFullAccess,
    };
    m_session = std::make_unique<ai::AiAgentSession>(ai::AiAgentSessionDeps{
        .model = m_model.get(),
        .composer = m_composer.get(),
        .tools = m_scheduler.get(),
        .approvals = m_approvals.get(),
        .vault = nullptr,
        .compaction = m_compaction.get(),
        .take_turn_settings = [settings]() -> std::expected<ai::AiTurnSettings, QString> {
            return settings;
        },
        .new_id = {},
        .rename = {},
        .first_message_title = {},
        .flow_listed = {},
        .check_attachments = {},
    });
    m_session->setEventSink([this](const ai::AiAgentEvent& event) { onEvent(event); });
}

void EvalRun::Rig::onEvent(const ai::AiAgentEvent& event) {
    if (const auto* card = std::get_if<ai::AiApprovalRequestedEvent>(&event)) {
        allowOnce(card->approval_id);
    } else if (const auto* done = std::get_if<ai::AiItemCompletedEvent>(&event)) {
        onItemCompleted(done->item);
    } else if (const auto* tokens = std::get_if<ai::AiTokenUsageEvent>(&event)) {
        m_packed = tokens->packed_tokens_avoided.value_or(m_packed);
    } else if (const auto* turn = std::get_if<ai::AiTurnCompletedEvent>(&event)) {
        if (turn->turn_id == m_waiting_turn) {
            m_last_terminal = turn->terminal;
            m_last_error_kind = turn->error_kind.value_or(QString());
            m_last_reason = turn->reason.value_or(QString());
            m_waiting_turn.clear();
        }
    }
}

/// What a technician would click on a card: allow once (never a session rule, never abort).
void EvalRun::Rig::allowOnce(const QString& approval_id) {
    QTimer::singleShot(0, [this, approval_id] {
        if (m_session && m_session->decideApproval(
                             approval_id, QString(ai::kAiApprovalChoiceAllowOnce), QString())) {
            ++m_approvals_given;
        }
    });
}

void EvalRun::Rig::onItemCompleted(const ai::AiTranscriptItem& item) {
    const bool completed = item.status == ai::kAiItemStatusCompleted;
    if (item.kind == ai::kAiItemKindAgentMessage && item.text.has_value()) {
        m_last_answer = *item.text;
    } else if (item.kind == ai::kAiItemKindCompaction && completed) {
        ++m_compactions;
    } else if (item.kind == ai::kAiItemKindToolCall && completed &&
               item.tool == QStringLiteral("recall_output")) {
        ++m_recalls;
    }
}

bool EvalRun::Rig::sendAndWait(const QString& text, int timeout_ms) {
    const auto accepted = m_session->sendMessage({.local_id = QUuid::createUuid().toString(),
                                                  .text = text,
                                                  .pre_round = {},
                                                  .display_text = {},
                                                  .attachment_ids = {}});
    if (!accepted) {
        m_last_terminal = QStringLiteral("refused: ") + accepted.error();
        return false;
    }
    m_waiting_turn = accepted->turn_id;
    QEventLoop loop;
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [this, &loop] {
        if (m_waiting_turn.isEmpty()) {
            loop.quit();
        }
    });
    deadline.start(timeout_ms);
    poll.start(1);
    loop.exec();
    if (!m_waiting_turn.isEmpty()) {
        m_session->stop();
        m_last_terminal = QString(kTimedOut);
        return false;
    }
    return m_last_terminal == ai::kAiTurnTerminalCompleted;
}

EvalTaskResult EvalRun::Rig::run(int turn_timeout_ms) {
    EvalTaskResult result;
    result.task_id = m_task.id;
    result.title = m_task.title;
    result.split = m_task.split;
    result.long_output = m_task.long_output;
    result.long_context = m_task.long_context;
    if (!m_store_ok) {
        result.terminal = QStringLiteral("notRun");
        result.failures.append(QStringLiteral("the chat folder could not be made"));
        return result;
    }
    for (const QString& message : m_task.messages) {
        m_last_error_kind.clear();
        m_last_reason.clear();
        if (!sendAndWait(message, turn_timeout_ms)) {
            noteFailedTurn(&result);
            break;
        }
    }
    result.terminal = m_last_terminal;
    judge(&result);
    result.passed = result.failures.isEmpty();
    return result;
}

/// Why the turn did not complete, as the turn said it (kind and reason), key-like text redacted.
void EvalRun::Rig::noteFailedTurn(EvalTaskResult* result) const {
    result->error_kind = m_last_error_kind;
    result->error_reason =
        ai::CredentialStore::redactSecrets(m_last_reason.trimmed()).left(kEvalReasonMaxChars);
    QString failure = QStringLiteral("the turn ended %1").arg(m_last_terminal);
    if (!result->error_kind.isEmpty()) {
        failure += QStringLiteral(" (%1)").arg(result->error_kind);
    }
    if (!result->error_reason.isEmpty()) {
        failure += QStringLiteral(": ") + result->error_reason;
    }
    result->failures.append(failure);
}

void EvalRun::Rig::judge(EvalTaskResult* result) const {
    for (const EvalFact& fact : m_task.facts) {
        const bool stated = matches(fact.pattern, m_last_answer);
        if (fact.before_compaction) {
            ++result->facts_before_compaction;
            result->facts_before_compaction_recalled += stated ? 1 : 0;
        }
        if (!stated) {
            result->failures.append(
                QStringLiteral("the answer does not state the %1").arg(fact.name));
        }
    }
    for (const EvalCall& call : m_task.calls) {
        const bool made = std::ranges::any_of(m_runner.calls(), [&call](const auto& made_call) {
            return made_call.name == call.tool && matches(call.pattern, made_call.arguments_json);
        });
        if (!made) {
            result->failures.append(
                QStringLiteral("no %1 call matched %2").arg(call.tool, call.pattern));
        }
    }
    result->requests = m_usage.requests;
    result->input_tokens = m_usage.input_tokens;
    result->cached_tokens = m_usage.cached_tokens;
    result->output_tokens = m_usage.output_tokens;
    result->cost = m_usage.cost;
    result->tool_calls = static_cast<int>(m_runner.calls().size());
    result->approvals = m_approvals_given;
    result->compactions = m_compactions;
    result->recalls = m_recalls;
    result->packed_tokens_avoided = m_packed;
}

EvalTaskResult EvalRun::run(const EvalTask& task, const EvalArm& arm, const EvalRunDeps& deps) {
    // Each run's chat lives in its own temporary folder under the run's root, gone after it.
    const QTemporaryDir folder(QDir(deps.root).filePath(QStringLiteral("run-XXXXXX")));
    if (!folder.isValid()) {
        EvalTaskResult result;
        result.task_id = task.id;
        result.title = task.title;
        result.split = task.split;
        result.terminal = QStringLiteral("notRun");
        result.failures.append(QStringLiteral("no folder for the run's chat"));
        return result;
    }
    Rig rig(task, arm, deps, folder.path());
    return rig.run(deps.turn_timeout_ms);
}

}  // namespace sak::test::eval
