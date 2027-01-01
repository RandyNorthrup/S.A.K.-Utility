// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_flow_chat_runs_forwarder.h"

#include "sak/ai_chat/ai_chat_session_host.h"
#include "sak/flows_panel.h"
#include "sak/logger.h"

#include <QThread>

#include <utility>

namespace sak::ai {

AiFlowChatRunsForwarder::AiFlowChatRunsForwarder(QString unbound_reason, QObject* parent)
    : QObject(parent), m_thread(QThread::currentThread()), m_reason(std::move(unbound_reason)) {}

AiFlowChatRunsForwarder::~AiFlowChatRunsForwarder() = default;

std::expected<void, QString> AiFlowChatRunsForwarder::bindTo(FlowsPanel& panel,
                                                             IAiToolRunner* runner,
                                                             AiApprovalService& approvals) {
    if (m_bound_once && m_panel.data() != &panel) {
        const QString refused = tr("The chat is already joined to another Workflows tab.");
        logWarning("AI chat: {}", refused.toStdString());
        return std::unexpected(refused);
    }
    const auto runs = panel.chatRuns(runner, approvals);
    if (!runs) {
        logWarning("AI chat: the Workflows tab's runs could not be joined: {}",
                   runs.error().toStdString());
        if (m_target == nullptr) {
            m_reason = runs.error();
        }
        return std::unexpected(runs.error());
    }
    if (m_target == &runs->get()) {
        return {};
    }
    m_target = &runs->get();
    m_panel = &panel;
    m_bound_once = true;
    m_reason.clear();
    // Before the panel's runs go (~FlowsPanel sends it first), never after: QObject::destroyed
    // comes when the panel's members, its runs among them, are already gone.
    connect(&panel, &FlowsPanel::chatRunsClosing, this, &AiFlowChatRunsForwarder::unbind);
    return {};
}

bool AiFlowChatRunsForwarder::isBound() const {
    return m_target != nullptr;
}

void AiFlowChatRunsForwarder::unbind() {
    m_target = nullptr;
    m_reason = tr("The Workflows tab has closed, so the chat cannot run workflows.");
}

flow::IFlowChatRuns* AiFlowChatRunsForwarder::target(const char* call) const {
    // The runs are called and deliver on their own thread (flow_chat_runs.h).
    Q_ASSERT(QThread::currentThread() == m_thread);
    if (QThread::currentThread() != m_thread) {
        logWarning("AI chat: the Workflows runs' {} was called from another thread; refused", call);
        return nullptr;
    }
    return m_target;
}

flow::FlowChatRefusal AiFlowChatRunsForwarder::refusal(flow::FlowChatRefusalCode code) const {
    return flow::FlowChatRefusal{
        .code = code,
        .message = m_reason.isEmpty() ? tr("The chat cannot reach the Workflows tab's runs.")
                                      : m_reason,
    };
}

QList<flow::FlowChatCatalogEntry> AiFlowChatRunsForwarder::catalog() const {
    if (const flow::IFlowChatRuns* runs = target("catalog")) {
        return runs->catalog();
    }
    return {};
}

std::expected<void, flow::FlowChatRefusal> AiFlowChatRunsForwarder::runFlow(
    const flow::FlowChatRunRequest& request, flow::IFlowChatSink* sink) {
    if (flow::IFlowChatRuns* runs = target("runFlow")) {
        return runs->runFlow(request, sink);
    }
    return std::unexpected(refusal(flow::FlowChatRefusalCode::FlowNotRunnable));
}

std::expected<void, flow::FlowChatRefusal> AiFlowChatRunsForwarder::flowStep(
    const flow::FlowChatStepRequest& request) {
    if (flow::IFlowChatRuns* runs = target("flowStep")) {
        return runs->flowStep(request);
    }
    return std::unexpected(refusal(flow::FlowChatRefusalCode::UnknownRun));
}

std::expected<void, flow::FlowChatRefusal> AiFlowChatRunsForwarder::answerQuestion(
    const QString& chat_id, const AiQuestionSettledEvent& settled) {
    if (flow::IFlowChatRuns* runs = target("answerQuestion")) {
        return runs->answerQuestion(chat_id, settled);
    }
    return std::unexpected(refusal(flow::FlowChatRefusalCode::UnknownQuestion));
}

void AiFlowChatRunsForwarder::callAbandoned(const QString& chat_id,
                                            const QString& call_id,
                                            const QString& reason) {
    if (flow::IFlowChatRuns* runs = target("callAbandoned")) {
        runs->callAbandoned(chat_id, call_id, reason);
        return;
    }
    logInfo("AI chat: a workflow call was abandoned with no Workflows runs joined");
}

void AiFlowChatRunsForwarder::cancelChat(const QString& chat_id, const QString& reason) {
    if (flow::IFlowChatRuns* runs = target("cancelChat")) {
        runs->cancelChat(chat_id, reason);
        return;
    }
    logInfo("AI chat: a chat's workflow runs were canceled with no Workflows runs joined");
}

std::function<std::optional<flow::FlowUnattendedHolder>()> aiChatUnattendedHolder(
    AiChatSessionHost* host) {
    return [host = QPointer<AiChatSessionHost>(host)] -> std::optional<flow::FlowUnattendedHolder> {
        if (host.isNull()) {
            return std::nullopt;
        }
        const std::optional<AiChatUnattendedHolder> held = host->unattendedHolder();
        if (!held) {
            return std::nullopt;
        }
        return flow::FlowUnattendedHolder{.chat_id = held->chat_id, .name = held->name};
    };
}

}  // namespace sak::ai
