// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// FlowRunner: actions (substitution, the policy rules, dispatch, results) and the questions a
// person answers (inputs, plain steps, checks, decisions, approvals).

#include "sak/ai/ai_recovery_policy.h"
#include "sak/flow/flow_lint.h"
#include "sak/flow/flow_runner.h"
#include "sak/flow/flow_schema.h"
#include "sak/flow/flow_substitution.h"

#include <QDateTime>
#include <QJsonArray>
#include <QRegularExpression>

#include <algorithm>

namespace sak::flow {

namespace {

constexpr int kEvidenceSummaryLength = 200;

QString kApprove() {
    return QStringLiteral("approve");
}
QString kDecline() {
    return QStringLiteral("decline");
}
QString kDone() {
    return QStringLiteral("done");
}
QString kSkip() {
    return QStringLiteral("skip");
}
QString kPass() {
    return QStringLiteral("pass");
}
QString kFail() {
    return QStringLiteral("fail");
}
QString kSucceeded() {
    return QStringLiteral("succeeded");
}
QString kFailed() {
    return QStringLiteral("failed");
}

QString now() {
    const QDateTime time = QDateTime::currentDateTime();
    return time.toOffsetFromUtc(time.offsetFromUtc()).toString(Qt::ISODate);
}

/// The higher of two risk classes.
QString higherRisk(const QString& first, const QString& second) {
    return FlowSchema::riskRank(second) > FlowSchema::riskRank(first) ? second : first;
}

QString evidenceFor(const FlowActionResult& result) {
    QString text = QStringLiteral("exit code %1").arg(result.exit_code);
    if (!result.output_sha256.isEmpty()) {
        text += QStringLiteral("; output sha256 %1").arg(result.output_sha256);
    }
    const QString summary = result.summary.simplified().left(kEvidenceSummaryLength);
    if (!summary.isEmpty()) {
        text += QStringLiteral("; ") + summary;
    }
    return text;
}

QJsonObject resultFields(const FlowActionResult& result) {
    QJsonObject fields = result.fields;
    fields.insert(QStringLiteral("success"), result.success);
    fields.insert(QStringLiteral("exit_code"), result.exit_code);
    if (!result.error.isEmpty()) {
        fields.insert(QStringLiteral("error_message"), result.error);
    }
    return fields;
}

}  // namespace

// ======================================================================
// Actions
// ======================================================================

FlowActionRequest FlowRunner::requestFor(const FlowNode& node, const QJsonObject& args) {
    FlowActionRequest request;
    request.request_id = nextId("action");
    request.run_id = m_run.run_id;
    request.flow_id = m_run.flow_id;
    request.node_id = node.id;
    request.title = node.title;
    if (node.action) {
        request.tool = node.action->tool;
        request.operation = node.action->operation;
    }
    request.args = args;
    request.risk = node.risk;
    request.mode = m_run.mode;
    return request;
}

void FlowRunner::stepAction(const FlowNode& node) {
    FlowRunItem* item = m_run.item(node.id);
    const FlowSubstitution filled = substituteFlowStep(node, m_run, m_doc.inputs);
    if (!filled.missing.isEmpty()) {
        const QString what = filled.missing.join(QStringLiteral(", "));
        close(FlowItemStatus::Failed,
              item,
              kFailed(),
              QStringLiteral("not run: no value for %1").arg(what));
        if (!failureIsHandled(node)) {
            stopRun(QStringLiteral("\"%1\" could not run: no value for %2").arg(node.title, what));
            return;
        }
        moveOn(node);
        return;
    }
    const FlowActionRequest request = requestFor(node, filled.args);
    m_pins.insert(request.request_id, filled.pin);
    m_requests.insert(request.request_id, request);
    const FlowVerdict verdict = m_host->judge(request);
    if (m_run.mode == FlowRunMode::Assisted && verdict.decision != FlowVerdict::Decision::Refuse) {
        FlowQuestion question;
        question.kind = FlowQuestion::Kind::Approval;
        question.title = node.title;
        question.text = node.body;
        question.choices = {kApprove(), kDecline()};
        question.action = request;
        question.policy_class = higherRisk(node.risk, verdict.policy_class);
        ask(question, node.id, request.request_id);
        return;
    }
    dispatch(node, request, verdict);
}

void FlowRunner::dispatch(const FlowNode& node,
                          const FlowActionRequest& request,
                          const FlowVerdict& verdict) {
    FlowRunItem* item = m_run.item(node.id);
    const QString policy_class = higherRisk(node.risk, verdict.policy_class);
    const bool catastrophic = verdict.catastrophic || policy_class == QLatin1String("catastrophic");
    if (verdict.decision == FlowVerdict::Decision::Refuse) {
        close(FlowItemStatus::Skipped,
              item,
              {},
              QStringLiteral("refused by S.A.K.'s policy: %1").arg(verdict.reason));
        notice(QStringLiteral("\"%1\" was refused: %2").arg(node.title, verdict.reason));
        moveOn(node);
        return;
    }
    if (m_run.mode == FlowRunMode::Unattended && catastrophic) {
        close(FlowItemStatus::Skipped, item, {}, QStringLiteral("refused in Unattended"));
        notice(QStringLiteral("\"%1\" was refused in Unattended: a catastrophic step runs only "
                              "with the technician's own confirmation (Step by step)")
                   .arg(node.title));
        moveOn(node);
        return;
    }
    if (!pinHolds(node, request)) {
        return;
    }
    item->status = FlowItemStatus::Running;
    item->started_at = now();
    m_pending.append({
        .question_id = {},
        .request_id = request.request_id,
        .kind = FlowQuestion::Kind::Evidence,
        .node_id = node.id,
        .choices = {},
    });
    save();
    m_host->run(request);
}

bool FlowRunner::pinHolds(const FlowNode& node, const FlowActionRequest& request) {
    const QJsonObject pin = m_pins.value(request.request_id);
    if (pin.isEmpty()) {
        return true;
    }
    // Asked again before every run: the disk under that number may have changed since the
    // technician confirmed it.
    const std::expected<void, QString> holds = m_host->verifyPin(request, pin);
    if (holds) {
        return true;
    }
    close(FlowItemStatus::Skipped,
          m_run.item(node.id),
          {},
          QStringLiteral("refused: the disk is not the one this step is pinned to: %1")
              .arg(holds.error()));
    stopRun(QStringLiteral("\"%1\" was refused because the disk did not match its pin: %2")
                .arg(node.title, holds.error()));
    return false;
}

void FlowRunner::decideApproval(const FlowNode& node,
                                const FlowAnswer& answer,
                                const QString& request_id) {
    if (!m_requests.contains(request_id)) {
        return;
    }
    const FlowActionRequest approved = m_requests.value(request_id);
    if (answer.choice != kApprove()) {
        close(FlowItemStatus::Skipped,
              m_run.item(node.id),
              {},
              QStringLiteral("declined by the technician") +
                  (answer.text.trimmed().isEmpty() ? QString()
                                                   : QStringLiteral(": ") + answer.text));
        moveOn(node);
        return;
    }
    // Judged again: the answer may come long after the question, and the PC may have changed.
    const FlowVerdict verdict = m_host->judge(approved);
    dispatch(node, approved, verdict);
}

void FlowRunner::actionFinished(const QString& request_id, const FlowActionResult& result) {
    const auto it = std::ranges::find_if(std::as_const(m_pending), [&](const Pending& pending) {
        return pending.request_id == request_id && pending.question_id.isEmpty();
    });
    if (it == m_pending.cend()) {
        return;  // not ours, or already closed
    }
    const QString node_id = it->node_id;
    m_pending.erase(it);
    const FlowNode* node = m_doc.node(node_id);
    FlowRunItem* item = m_run.item(node_id);
    if (node != nullptr && item != nullptr) {
        finishAction(item, *node, result);
    }
    advance();
}

void FlowRunner::finishAction(FlowRunItem* item,
                              const FlowNode& node,
                              const FlowActionResult& result) {
    item->result = resultFields(result);
    if (result.success) {
        close(FlowItemStatus::Done, item, kSucceeded(), evidenceFor(result));
        moveOn(node);
        return;
    }
    close(FlowItemStatus::Failed,
          item,
          kFailed(),
          result.error.isEmpty() ? QStringLiteral("exit code %1").arg(result.exit_code)
                                 : result.error);
    if (m_run.stopping || failureIsHandled(node)) {
        moveOn(node);
        return;
    }
    ai::AiFailureContext failure;
    failure.workflow_id = m_run.flow_id;
    failure.phase_id = node.id;
    failure.phase_type = QStringLiteral("tool_action");
    if (node.action) {
        failure.tool_name = node.action->tool;
    }
    failure.risk = node.risk;
    failure.error_message = item->reason;
    if (ai::AiRecoveryPolicy::classifyFailure(failure).safe_to_continue) {
        moveOn(node);
        return;
    }
    stopRun(QStringLiteral("\"%1\" failed: %2").arg(node.title, item->reason));
}

bool FlowRunner::failureIsHandled(const FlowNode& node) const {
    const QString decide = QStringLiteral("result:") + node.id;
    return std::ranges::any_of(m_doc.mainPathFrom(node.id), [this, &decide](const FlowEdge& edge) {
        const FlowNode* next = m_doc.node(edge.to);
        return next != nullptr && next->kind == QLatin1String("decision") && next->decide == decide;
    });
}

// ======================================================================
// Questions
// ======================================================================

void FlowRunner::ask(FlowQuestion question, const QString& node_id, const QString& request_id) {
    question.question_id = nextId("question");
    question.node_id = node_id;
    if (FlowRunItem* item = m_run.item(node_id); item != nullptr) {
        item->status = FlowItemStatus::Waiting;
    }
    m_pending.append({
        .question_id = question.question_id,
        .request_id = request_id,
        .kind = question.kind,
        .node_id = node_id,
        .choices = question.choices,
    });
    save();
    m_host->ask(question);
}

void FlowRunner::askInputs() {
    for (const FlowInput& input : std::as_const(m_doc.inputs)) {
        if (!input.required || !m_run.inputs.value(input.id).toString().trimmed().isEmpty()) {
            continue;
        }
        FlowQuestion question;
        question.kind = FlowQuestion::Kind::Input;
        question.title = input.label;
        question.text = input.id;
        question.choices = input.choices;
        question.question_id = nextId("input");
        m_pending.append({
            .question_id = question.question_id,
            .request_id = {},
            .kind = question.kind,
            .node_id = input.id,
            .choices = input.choices,
        });
        m_host->ask(question);
    }
}

void FlowRunner::stepAsk(const FlowNode& node) {
    FlowQuestion question;
    question.kind = node.kind == QLatin1String("check") ? FlowQuestion::Kind::Check
                                                        : FlowQuestion::Kind::Evidence;
    question.title = node.title;
    question.text = node.body;
    if (!node.checks.isEmpty()) {
        question.text += QStringLiteral("\n\nChecks:\n- ") +
                         node.checks.join(QStringLiteral("\n- "));
    }
    question.choices = question.kind == FlowQuestion::Kind::Check ? QStringList{kPass(), kFail()}
                                                                  : QStringList{kDone(), kSkip()};
    ask(question, node.id);
}

void FlowRunner::stepDecision(const FlowNode& node) {
    const QString target = FlowSchema::decideResultNode(node.decide);
    if (target.isEmpty()) {
        FlowQuestion question;
        question.kind = FlowQuestion::Kind::Choice;
        question.title = node.title;
        question.text = node.body;
        for (const FlowEdge& edge : m_doc.mainPathFrom(node.id)) {
            question.choices.append(edge.label);
        }
        ask(question, node.id);
        return;
    }
    const FlowRunItem* decided = m_run.item(target);
    const QString outcome = decided != nullptr ? decided->outcome : QString();
    QString label = QStringLiteral("otherwise");
    for (const FlowEdge& edge : m_doc.mainPathFrom(node.id)) {
        if (!outcome.isEmpty() && edge.label == outcome) {
            label = outcome;
        }
    }
    const QString seen = outcome.isEmpty() ? QStringLiteral("did not run") : outcome;
    close(FlowItemStatus::Done,
          m_run.item(node.id),
          kSucceeded(),
          QStringLiteral("\"%1\" %2, so the way \"%3\" was taken")
              .arg(decided != nullptr ? decided->title : target, seen, label));
    moveOn(node, label);
}

std::expected<void, QString> FlowRunner::answer(const FlowAnswer& answer) {
    const auto it = std::ranges::find_if(std::as_const(m_pending), [&](const Pending& pending) {
        return !answer.question_id.isEmpty() && pending.question_id == answer.question_id;
    });
    if (it == m_pending.cend()) {
        return std::unexpected(QStringLiteral("that question is not open"));
    }
    if (auto valid = checkAnswer(*it, answer); !valid) {
        return valid;
    }
    const Pending pending = m_pending.takeAt(it - m_pending.cbegin());
    applyAnswer(pending, answer);
    advance();
    return {};
}

std::expected<void, QString> FlowRunner::skipQuestion(const QString& question_id,
                                                      const QString& reason) {
    if (!m_run.stopping) {
        // A run that goes on has someone to ask: its questions are answered, never skipped.
        return std::unexpected(
            QStringLiteral("only a stopped run closes a question nobody was asked"));
    }
    const auto it = std::ranges::find_if(std::as_const(m_pending), [&](const Pending& pending) {
        return !question_id.isEmpty() && pending.question_id == question_id;
    });
    if (it == m_pending.cend()) {
        return std::unexpected(QStringLiteral("that question is not open"));
    }
    const Pending pending = m_pending.takeAt(it - m_pending.cbegin());
    FlowRunItem* item = m_run.item(pending.node_id);
    if (item != nullptr && item->open()) {
        close(FlowItemStatus::Skipped, item, {}, reason);
    }
    if (const FlowNode* node = m_doc.node(pending.node_id); node != nullptr) {
        moveOn(*node);  // the run is stopping: only the always-run steps are left
    }
    advance();
    return {};
}

std::optional<QString> flowInputValueProblem(const FlowInput& input, const QString& text) {
    const QString value = text.trimmed();
    if (value.isEmpty()) {
        return QStringLiteral("a value is required");
    }
    if (!input.choices.isEmpty() && !input.choices.contains(value)) {
        return QStringLiteral("the value must be one of: %1")
            .arg(input.choices.join(QStringLiteral(", ")));
    }
    static const QRegularExpression kWhole(QStringLiteral("^\\d{1,15}$"));
    if (input.type == QLatin1String("number") && !kWhole.match(value).hasMatch()) {
        return QStringLiteral("this value is a whole number");
    }
    return std::nullopt;
}

std::expected<void, QString> FlowRunner::checkInputAnswer(const Pending& pending,
                                                          const FlowAnswer& answer) const {
    // An input's question is asked under the input's id (askInputs).
    const auto input = std::ranges::find_if(m_doc.inputs, [&pending](const FlowInput& declared) {
        return declared.id == pending.node_id;
    });
    if (input == m_doc.inputs.cend()) {
        return std::unexpected(
            QStringLiteral("the workflow has no input \"%1\"").arg(pending.node_id));
    }
    if (const std::optional<QString> problem = flowInputValueProblem(*input, answer.text)) {
        return std::unexpected(*problem);
    }
    return {};
}

std::expected<void, QString> FlowRunner::checkAnswer(const Pending& pending,
                                                     const FlowAnswer& answer) const {
    if (pending.kind == FlowQuestion::Kind::Input) {
        return checkInputAnswer(pending, answer);
    }
    if (const std::optional<QString> problem =
            flowAnswerProblem(pending.kind, pending.choices, answer)) {
        return std::unexpected(*problem);
    }
    return {};
}

std::optional<QString> flowAnswerProblem(FlowQuestion::Kind kind,
                                         const QStringList& choices,
                                         const FlowAnswer& answer) {
    if (!choices.contains(answer.choice)) {
        return QStringLiteral("the answer must be one of: %1")
            .arg(choices.join(QStringLiteral(", ")));
    }
    const bool needs_text = kind == FlowQuestion::Kind::Evidence ||
                            kind == FlowQuestion::Kind::Check;
    if (needs_text && answer.text.trimmed().isEmpty()) {
        return QStringLiteral("evidence or a reason is required");
    }
    return std::nullopt;
}

void FlowRunner::applyAnswer(const Pending& pending, const FlowAnswer& answer) {
    const QString text = answer.text.trimmed();
    if (pending.kind == FlowQuestion::Kind::Input) {
        m_run.inputs.insert(pending.node_id, text);
        return;
    }
    const FlowNode* node = m_doc.node(pending.node_id);
    FlowRunItem* item = m_run.item(pending.node_id);
    if (node == nullptr || item == nullptr) {
        return;
    }
    if (pending.kind == FlowQuestion::Kind::Approval) {
        decideApproval(*node, answer, pending.request_id);
        return;
    }
    closeFromAnswer(*node, item, pending, answer);
}

void FlowRunner::closeFromAnswer(const FlowNode& node,
                                 FlowRunItem* item,
                                 const Pending& pending,
                                 const FlowAnswer& answer) {
    const QString text = answer.text.trimmed();
    switch (pending.kind) {
    case FlowQuestion::Kind::Check:
        close(answer.choice == kPass() ? FlowItemStatus::Done : FlowItemStatus::Failed,
              item,
              answer.choice == kPass() ? kSucceeded() : kFailed(),
              text);
        // A failed check stops the run (only the always-run steps go on) unless the next step
        // is a decision on this check's result: "this is not right" never falls through.
        if (answer.choice != kPass() && !failureIsHandled(node)) {
            stopRun(QStringLiteral("the check \"%1\" failed: %2").arg(node.title, text));
            return;
        }
        moveOn(node);
        return;
    case FlowQuestion::Kind::Choice:
        close(FlowItemStatus::Done,
              item,
              kSucceeded(),
              QStringLiteral("chose \"%1\"%2")
                  .arg(answer.choice, text.isEmpty() ? QString() : QStringLiteral(": ") + text));
        moveOn(node, answer.choice);
        return;
    default:
        close(answer.choice == kSkip() ? FlowItemStatus::Skipped : FlowItemStatus::Done,
              item,
              answer.choice == kSkip() ? QString() : kSucceeded(),
              text);
        moveOn(node);
    }
}

}  // namespace sak::flow
