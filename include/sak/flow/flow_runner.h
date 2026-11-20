// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_runner.h
/// @brief Walks one workflow run: asks for missing inputs, runs each action through the host's
/// policy, asks the technician (or the AI) for each plain step, check and decision, and keeps
/// the checklist honest -- every step ends done with evidence, failed, or skipped with a reason.
///
/// The policy rules that do not depend on the host live here, so no host and no workflow can
/// get round them:
///  - every action is judged by the host from its real substituted command, and the class used
///    is the higher of the author's risk and the host's;
///  - Assisted asks before every action (approve or decline, never "always"), and an approval is
///    judged again before it runs;
///  - Unattended asks nothing, and a catastrophic action is refused with a notice and never
///    reaches the host's runner;
///  - after a failure that the recovery policy says is not safe to continue past, or a cancel,
///    only the steps marked to always run are run;
///  - finish refuses while any step is open; abandon needs a reason.
///
/// Event-driven: nothing here blocks. The host reports through actionFinished() and answer().

#include "sak/flow/flow_document.h"
#include "sak/flow/flow_run.h"
#include "sak/flow/flow_run_host.h"

#include <QHash>
#include <QObject>
#include <QString>

#include <expected>
#include <functional>
#include <optional>

namespace sak::flow {

/// Persists the run after every change (FlowRunStore::save in the program; a fake in tests).
using FlowRunSaver = std::function<std::expected<void, QString>(const FlowRun& run)>;

/// Why @p text is not a value @p input takes (empty, not one of its choices, or not a whole
/// number for a number input), or nothing. The runner checks every answer to an input with it,
/// and a run started from the chat checks the values it is given with it.
[[nodiscard]] std::optional<QString> flowInputValueProblem(const FlowInput& input,
                                                           const QString& text);
/// Why @p answer is not one a question of @p kind offering @p choices takes (a choice it does not
/// offer, or no evidence or reason for a plain step or a check), or nothing. An input's answer is
/// flowInputValueProblem's. The runner checks every other answer with it, and the chat checks the
/// AI's answer to a step with it.
[[nodiscard]] std::optional<QString> flowAnswerProblem(FlowQuestion::Kind kind,
                                                       const QStringList& choices,
                                                       const FlowAnswer& answer);

struct FlowRunStart {
    QString run_id;
    FlowRunMode mode{FlowRunMode::Assisted};
    FlowRunDriver driver{FlowRunDriver::Technician};
    QJsonObject inputs;
    QString user_message;
    QString flow_rev;
};

class FlowRunner : public QObject {
    Q_OBJECT

public:
    FlowRunner(IFlowRunHost* host, FlowRunSaver saver, QObject* parent = nullptr);

    /// Start @p doc (validated, lint-clean, parts resolved). Refused when it has no single start.
    [[nodiscard]] std::expected<void, QString> start(const FlowDoc& doc, const FlowRunStart& start);
    /// Continue a stored run of @p doc. A step that was running when S.A.K. stopped is marked
    /// failed (its result is unknown) and never run again on its own.
    [[nodiscard]] std::expected<void, QString> resume(const FlowDoc& doc, FlowRun run);

    /// The host's report for one action.
    void actionFinished(const QString& request_id, const FlowActionResult& result);
    /// A person's (or the AI's) answer to one question.
    [[nodiscard]] std::expected<void, QString> answer(const FlowAnswer& answer);
    /// Close open question @p question_id unasked: its step is skipped with @p reason, exactly.
    /// Only a stopping run does this (nobody is left to ask); otherwise it is refused.
    [[nodiscard]] std::expected<void, QString> skipQuestion(const QString& question_id,
                                                            const QString& reason);
    /// Stop: the running action is cancelled, the open steps are skipped, the always-run steps run.
    void cancel(const QString& reason);
    /// Close the run. Refused while any step is open.
    [[nodiscard]] std::expected<void, QString> finish();
    /// Close an unfinished run on purpose. A reason is required.
    [[nodiscard]] std::expected<void, QString> abandon(const QString& reason);

    [[nodiscard]] const FlowRun& run() const { return m_run; }

Q_SIGNALS:
    /// The run changed and was saved; read it with run().
    void runChanged();
    void noticeAdded(const QString& notice);

private:
    struct Pending {
        QString question_id;
        QString request_id;
        FlowQuestion::Kind kind{FlowQuestion::Kind::Evidence};
        QString node_id;
        QStringList choices;
    };

    void advance();
    /// One step of the walk; false when it has to wait (or the run is closed).
    bool walkOnce();
    void closeFromAnswer(const FlowNode& node,
                         FlowRunItem* item,
                         const Pending& pending,
                         const FlowAnswer& answer);
    void step(const FlowNode& node);
    void stepStart(const FlowNode& node);
    void stepAction(const FlowNode& node);
    void stepAsk(const FlowNode& node);
    void stepDecision(const FlowNode& node);
    [[nodiscard]] std::expected<void, QString> checkInputAnswer(const Pending& pending,
                                                                const FlowAnswer& answer) const;
    [[nodiscard]] std::expected<void, QString> checkAnswer(const Pending& pending,
                                                           const FlowAnswer& answer) const;
    void dispatch(const FlowNode& node,
                  const FlowActionRequest& request,
                  const FlowVerdict& verdict);
    /// False (and the step refused, the run stopped) when the host says the pinned disk changed.
    [[nodiscard]] bool pinHolds(const FlowNode& node, const FlowActionRequest& request);
    void decideApproval(const FlowNode& node, const FlowAnswer& answer, const QString& request_id);
    void finishAction(FlowRunItem* item, const FlowNode& node, const FlowActionResult& result);
    void applyAnswer(const Pending& pending, const FlowAnswer& answer);
    void askInputs();
    void ask(FlowQuestion question, const QString& node_id, const QString& request_id = {});
    void moveOn(const FlowNode& from, const QString& label = {});
    void reachEnd();
    void stopRun(const QString& reason);
    void skipOpen(const QString& reason, bool keep_always);
    [[nodiscard]] QString nextAlways() const;
    [[nodiscard]] bool failureIsHandled(const FlowNode& node) const;
    static void close(FlowItemStatus status,
                      FlowRunItem* item,
                      const QString& outcome,
                      const QString& text);
    void notice(const QString& text);
    void save();
    [[nodiscard]] QString nextId(const char* prefix);
    [[nodiscard]] FlowActionRequest requestFor(const FlowNode& node, const QJsonObject& args);

    IFlowRunHost* m_host;
    FlowRunSaver m_saver;
    FlowDoc m_doc;
    FlowRun m_run;
    QVector<Pending> m_pending;
    QHash<QString, FlowActionRequest> m_requests;
    QHash<QString, QJsonObject> m_pins;  ///< request id -> the filled pin of a pinned step
    QString m_save_error;
    int m_counter{0};
    bool m_advancing{false};
    bool m_reached_end{false};
};

}  // namespace sak::flow
