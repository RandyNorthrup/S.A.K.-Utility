// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// FlowRunner: the walk, the checklist and the policy rules no host can change. The action
// dispatch and the answers are in flow_runner_steps.cpp.

#include "sak/flow/flow_runner.h"

#include "sak/flow/flow_schema.h"

#include <QDateTime>

#include <utility>

namespace sak::flow {

namespace {

/// Bound on steps walked in one advance(): a workflow has at most FlowLimits::kNodes nodes, and
/// each is entered once, so a walk longer than this is a bug, not a long workflow.
constexpr int kMaxWalk = FlowLimits::kNodes * 4;

QString now() {
    const QDateTime time = QDateTime::currentDateTime();
    return time.toOffsetFromUtc(time.offsetFromUtc()).toString(Qt::ISODate);
}

}  // namespace

FlowRunner::FlowRunner(IFlowRunHost* host, FlowRunSaver saver, QObject* parent)
    : QObject(parent), m_host(host), m_saver(std::move(saver)) {
    Q_ASSERT(m_host != nullptr);
}

QString FlowRunner::nextId(const char* prefix) {
    return QStringLiteral("%1-%2-%3").arg(QLatin1String(prefix), m_run.run_id).arg(++m_counter);
}

std::expected<void, QString> FlowRunner::start(const FlowDoc& doc, const FlowRunStart& start) {
    const FlowNode* first = doc.startNode();
    if (first == nullptr) {
        return std::unexpected(QStringLiteral("the workflow has no single start step"));
    }
    m_doc = doc;
    m_run = FlowRun{};
    m_pending.clear();
    m_reached_end = false;
    m_run.run_id = start.run_id;
    m_run.flow_id = doc.id;
    m_run.flow_name = doc.name;
    m_run.flow_rev = start.flow_rev;
    m_run.mode = start.mode;
    m_run.driver = start.driver;
    m_run.inputs = start.inputs;
    m_run.user_message = start.user_message;
    m_run.current = first->id;
    m_run.created_at = now();
    for (const FlowNode& node : doc.nodes) {
        if (node.isSideNote()) {
            continue;
        }
        FlowRunItem item;
        item.node_id = node.id;
        item.kind = node.kind;
        item.title = node.title;
        item.always = node.always;
        m_run.items.append(item);
    }
    m_advancing =
        true;  // answers given at once must not start the walk before every input is asked
    askInputs();
    m_advancing = false;
    save();
    advance();
    return {};
}

std::expected<void, QString> FlowRunner::resume(const FlowDoc& doc, FlowRun run) {
    if (run.state != FlowRunState::Open) {
        return std::unexpected(QStringLiteral("the run %1 is already closed").arg(run.run_id));
    }
    if (run.flow_id != doc.id) {
        return std::unexpected(QStringLiteral("the run %1 is of another workflow").arg(run.run_id));
    }
    m_doc = doc;
    m_run = std::move(run);
    m_pending.clear();
    m_reached_end = false;
    QString interrupted;
    for (FlowRunItem& item : m_run.items) {
        if (item.status == FlowItemStatus::Running) {
            close(FlowItemStatus::Failed,
                  &item,
                  QStringLiteral("failed"),
                  QStringLiteral("S.A.K. stopped while this step was running, so its result is "
                                 "unknown; check the PC before going on"));
            interrupted = item.title;
        } else if (item.status == FlowItemStatus::Waiting) {
            item.status = FlowItemStatus::Todo;
        }
    }
    if (!interrupted.isEmpty()) {
        stopRun(QStringLiteral("S.A.K. stopped while \"%1\" was running").arg(interrupted));
    }
    m_advancing = true;
    askInputs();
    m_advancing = false;
    save();
    advance();
    return {};
}

// ======================================================================
// The walk
// ======================================================================

void FlowRunner::advance() {
    if (m_advancing) {
        return;  // an answer given inside a host call: the outer walk picks it up
    }
    m_advancing = true;
    for (int walked = 0; walked < kMaxWalk && walkOnce(); ++walked) {}
    m_advancing = false;
    save();
}

bool FlowRunner::walkOnce() {
    if (m_run.state != FlowRunState::Open || !m_pending.isEmpty() || !m_save_error.isEmpty()) {
        return false;  // a run that cannot be saved takes no further step: it could not be resumed
    }
    if (m_run.stopping && m_run.current.isEmpty()) {
        m_run.current = nextAlways();
    }
    if (m_run.current.isEmpty()) {
        reachEnd();
        return !m_run.current.isEmpty();
    }
    const FlowNode* node = m_doc.node(m_run.current);
    const FlowRunItem* item = m_run.item(m_run.current);
    if (node == nullptr || item == nullptr) {
        stopRun(QStringLiteral("the workflow has no step \"%1\"").arg(m_run.current));
        return true;
    }
    if (!item->open()) {
        stopRun(QStringLiteral("the workflow came back to \"%1\", which already ran; a run "
                               "takes each step once")
                    .arg(item->title));
        return true;
    }
    step(*node);  // a host may answer at once; only what is still out stops the walk
    return true;
}

void FlowRunner::step(const FlowNode& node) {
    if (node.kind == QLatin1String("start")) {
        stepStart(node);
        return;
    }
    if (node.kind == QLatin1String("decision")) {
        stepDecision(node);
        return;
    }
    if (node.kind == QLatin1String("goto")) {
        close(FlowItemStatus::Done,
              m_run.item(node.id),
              QStringLiteral("succeeded"),
              QStringLiteral("this workflow continues in \"%1\"").arg(node.goto_flow));
        notice(QStringLiteral("Open the workflow \"%1\" to go on.").arg(node.goto_flow));
        m_run.current.clear();
        return;
    }
    if (node.action) {
        stepAction(node);
        return;
    }
    stepAsk(node);
}

void FlowRunner::stepStart(const FlowNode& node) {
    close(FlowItemStatus::Done,
          m_run.item(node.id),
          QStringLiteral("succeeded"),
          QStringLiteral("started"));
    moveOn(node);
}

void FlowRunner::moveOn(const FlowNode& from, const QString& label) {
    if (m_run.stopping) {
        m_run.current.clear();  // only the always-run steps are left; advance() picks them
        return;
    }
    const QVector<FlowEdge> out = m_doc.mainPathFrom(from.id);
    m_run.current.clear();
    for (const FlowEdge& edge : out) {
        if (label.isEmpty() || edge.label == label) {
            m_run.current = edge.to;
            return;
        }
    }
}

void FlowRunner::reachEnd() {
    if (!m_reached_end) {
        m_reached_end = true;
        skipOpen(QStringLiteral("not on the path this run took"), true);
    }
    const QString always = nextAlways();
    if (!always.isEmpty()) {
        m_run.stopping = true;
        m_run.current = always;
    }
}

void FlowRunner::stopRun(const QString& reason) {
    m_run.stopping = true;
    m_run.stop_reason = reason;
    m_run.current.clear();
    notice(reason);
    skipOpen(reason, true);
}

void FlowRunner::skipOpen(const QString& reason, bool keep_always) {
    for (FlowRunItem& item : m_run.items) {
        if (item.status == FlowItemStatus::Todo && !(keep_always && item.always)) {
            close(FlowItemStatus::Skipped, &item, {}, reason);
        }
    }
}

QString FlowRunner::nextAlways() const {
    for (const FlowRunItem& item : m_run.items) {
        if (item.always && item.status == FlowItemStatus::Todo) {
            return item.node_id;
        }
    }
    return {};
}

void FlowRunner::cancel(const QString& reason) {
    if (m_run.state != FlowRunState::Open) {
        return;
    }
    const QString why = QStringLiteral("cancelled: %1").arg(reason.simplified());
    QVector<Pending> keep;
    for (const Pending& pending : std::as_const(m_pending)) {
        if (!pending.request_id.isEmpty() && pending.kind != FlowQuestion::Kind::Approval) {
            m_host->cancel(pending.request_id);  // its result still arrives and closes the step
            keep.append(pending);
            continue;
        }
        if (FlowRunItem* item = m_run.item(pending.node_id); item != nullptr && item->open()) {
            close(FlowItemStatus::Skipped, item, {}, why);
        }
    }
    m_pending = keep;
    stopRun(why);
    advance();
}

std::expected<void, QString> FlowRunner::finish() {
    if (m_run.state != FlowRunState::Open) {
        return std::unexpected(QStringLiteral("the run is already closed"));
    }
    QStringList open;
    for (const FlowRunItem& item : std::as_const(m_run.items)) {
        if (item.open()) {
            open.append(item.title);
        }
    }
    if (!open.isEmpty() || !m_pending.isEmpty()) {
        return std::unexpected(QStringLiteral("the run cannot finish while steps are open: %1")
                                   .arg(open.join(QStringLiteral(", "))));
    }
    m_run.state = FlowRunState::Finished;
    m_run.updated_at = now();
    save();
    return {};
}

std::expected<void, QString> FlowRunner::abandon(const QString& reason) {
    const QString why = reason.simplified();
    if (why.isEmpty()) {
        return std::unexpected(QStringLiteral("a reason is required to abandon a run"));
    }
    if (m_run.state != FlowRunState::Open) {
        return std::unexpected(QStringLiteral("the run is already closed"));
    }
    for (const Pending& pending : std::as_const(m_pending)) {
        if (!pending.request_id.isEmpty() && pending.kind != FlowQuestion::Kind::Approval) {
            return std::unexpected(
                QStringLiteral("an action is still running; cancel the run and wait for it"));
        }
    }
    m_pending.clear();
    for (FlowRunItem& item : m_run.items) {
        if (item.open()) {
            close(FlowItemStatus::Skipped, &item, {}, QStringLiteral("abandoned: ") + why);
        }
    }
    m_run.state = FlowRunState::Abandoned;
    m_run.end_reason = why;
    save();
    return {};
}

// ======================================================================
// Bookkeeping
// ======================================================================

void FlowRunner::close(FlowItemStatus status,
                       FlowRunItem* item,
                       const QString& outcome,
                       const QString& text) {
    if (item == nullptr) {
        return;
    }
    item->status = status;
    item->outcome = outcome;
    if (status == FlowItemStatus::Done) {
        item->evidence = text;
    } else {
        item->reason = text;
    }
    item->ended_at = now();
}

void FlowRunner::notice(const QString& text) {
    if (text.isEmpty() || m_run.notices.contains(text)) {
        return;
    }
    m_run.notices.append(text);
    Q_EMIT noticeAdded(text);
}

void FlowRunner::save() {
    m_run.updated_at = now();
    if (m_saver) {
        if (auto saved = m_saver(m_run); !saved && m_save_error.isEmpty()) {
            m_save_error = saved.error();
            notice(QStringLiteral("The run could not be saved, so it takes no further step: %1")
                       .arg(saved.error()));
        }
    }
    Q_EMIT runChanged();
}

}  // namespace sak::flow
