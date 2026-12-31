// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_flow_chat_runs_forwarder.h
/// @brief The chat's way to the Workflows engine's chat runs (FlowsPanel::chatRuns), bound after
/// the chat's one tool runner exists.
///
/// The runner's flow family takes its IFlowChatRuns once, when the runner is made; the Workflows
/// tab's FlowChatRuns can only be made with that runner (and the chat's approval service). This
/// forwarder breaks the circle: it is the runner's IFlowChatRuns from the start, and bindTo()
/// joins it to the tab's runs once both exist. Until then, after a refused bind, and after the
/// tab's panel starts going, every call is refused with the reason (catalog() is empty;
/// callAbandoned() and cancelChat() are logged and do nothing). It never holds a run object that
/// is gone: it lets go on FlowsPanel::chatRunsClosing(), which the panel sends before its runs go.
///
/// Bound once: a second bind to another panel's runs is refused and logged, as chatRuns() refuses
/// another runner. Everything happens on the thread it was made on (the runs' own contract); a
/// call from another thread is refused and logged.

#include "sak/flow/flow_chat_runs.h"
#include "sak/flow/flow_chat_runs_service.h"

#include <QObject>
#include <QPointer>
#include <QString>

#include <expected>
#include <functional>
#include <optional>

class QThread;

namespace sak {
class FlowsPanel;
}  // namespace sak

namespace sak::ai {

class AiApprovalService;
class AiChatSessionHost;
class IAiToolRunner;

class AiFlowChatRunsForwarder final
    : public QObject
    , public flow::IFlowChatRuns {
    Q_OBJECT

public:
    /// @p unbound_reason is every call's refusal until a bind succeeds.
    explicit AiFlowChatRunsForwarder(QString unbound_reason, QObject* parent = nullptr);
    ~AiFlowChatRunsForwarder() override;
    AiFlowChatRunsForwarder(const AiFlowChatRunsForwarder&) = delete;
    AiFlowChatRunsForwarder& operator=(const AiFlowChatRunsForwarder&) = delete;
    AiFlowChatRunsForwarder(AiFlowChatRunsForwarder&&) = delete;
    AiFlowChatRunsForwarder& operator=(AiFlowChatRunsForwarder&&) = delete;

    /// Joins @p panel's chat runs (FlowsPanel::chatRuns with @p runner and @p approvals). A
    /// refusal leaves this unbound and becomes its reason; a second bind to another panel is
    /// refused and logged.
    std::expected<void, QString> bindTo(FlowsPanel& panel,
                                        IAiToolRunner* runner,
                                        AiApprovalService& approvals);
    /// True while calls reach the panel's runs.
    [[nodiscard]] bool isBound() const;
    /// Why calls are refused now (empty while bound).
    [[nodiscard]] QString refusalReason() const { return m_reason; }

    [[nodiscard]] QList<flow::FlowChatCatalogEntry> catalog() const override;
    [[nodiscard]] std::expected<void, flow::FlowChatRefusal> runFlow(
        const flow::FlowChatRunRequest& request, flow::IFlowChatSink* sink) override;
    [[nodiscard]] std::expected<void, flow::FlowChatRefusal> flowStep(
        const flow::FlowChatStepRequest& request) override;
    [[nodiscard]] std::expected<void, flow::FlowChatRefusal> answerQuestion(
        const QString& chat_id, const AiQuestionSettledEvent& settled) override;
    void callAbandoned(const QString& chat_id,
                       const QString& call_id,
                       const QString& reason) override;
    void cancelChat(const QString& chat_id, const QString& reason) override;

private:
    /// The panel's runs, or null (unbound, or a call from another thread, refused and logged).
    [[nodiscard]] flow::IFlowChatRuns* target(const char* call) const;
    /// The panel's runs are going: every call is refused from now on.
    void unbind();
    [[nodiscard]] flow::FlowChatRefusal refusal(flow::FlowChatRefusalCode code) const;

    QThread* m_thread{nullptr};
    flow::IFlowChatRuns* m_target{nullptr};
    /// The panel bound once, kept to refuse a second bind to another one.
    QPointer<FlowsPanel> m_panel;
    bool m_bound_once{false};
    QString m_reason;
};

/// The chat's holder of Unattended for FlowsPanel::setUnattendedHolder (one Unattended execution
/// at a time, program-wide): @p host's unattendedHolder(), field for field, read at every check;
/// nothing once the host is gone, or with none.
[[nodiscard]] std::function<std::optional<flow::FlowUnattendedHolder>()> aiChatUnattendedHolder(
    AiChatSessionHost* host);

}  // namespace sak::ai
